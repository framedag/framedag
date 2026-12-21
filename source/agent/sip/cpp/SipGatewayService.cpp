// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "SipGatewayService.h"

#include <algorithm>
#include <chrono>
#include <poll.h>

#include <Metrics.h>

namespace owt_sip {

DEFINE_LOGGER(SipGatewayService, "owt.SipGatewayService");

namespace {

class NoopServerListener final : public owt_base::InternalServer::Listener {
public:
    void onConnected(const std::string&) override {}
    void onDisconnected(const std::string&) override {}
};

class NoopClientListener final : public owt_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

NoopServerListener g_noopServerListener;
NoopClientListener g_noopClientListener;

bool sameSource(const owt::sip_gateway::InternalSource& a,
                const owt::sip_gateway::InternalSource& b)
{
    return a.id() == b.id() && a.ip() == b.ip() && a.port() == b.port() &&
           a.usetls() == b.usetls();
}

} // namespace

SipGatewayService::SipGatewayService(SipGatewayConfig config)
    : m_config(std::move(config))
    , m_sipSock(m_ioc)
{
}

SipGatewayService::~SipGatewayService()
{
    shutdown();
}

bool SipGatewayService::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return true;
    }

    if (!m_config.tlsCertFile.empty() && !m_config.tlsKeyFile.empty()) {
        m_internalServer = std::make_unique<owt_base::InternalServer>(
            "tcp", 0, 0, &g_noopServerListener, m_config.tlsCertFile, m_config.tlsKeyFile);
    } else {
        m_internalServer = std::make_unique<owt_base::InternalServer>(
            "tcp", 0, 0, &g_noopServerListener);
    }

    try {
        const auto addr = boost::asio::ip::make_address(m_config.sipIp);
        const boost::asio::ip::udp::endpoint ep(addr, m_config.sipPort);
        m_sipSock.open(ep.protocol());
        m_sipSock.set_option(boost::asio::socket_base::reuse_address(true));
        m_sipSock.bind(ep);
        m_sipListeningPort = m_sipSock.local_endpoint().port();
    } catch (const std::exception& ex) {
        ELOG_ERROR("Failed to bind SIP UDP socket %s:%u: %s",
                   m_config.sipIp.c_str(), m_config.sipPort, ex.what());
        m_running.store(false, std::memory_order_release);
        return false;
    }

    m_sipThread = std::thread([this] { sipReceiveLoop(); });
    ELOG_INFO("SipGatewayService started (sip=%s:%u, internal=%u)",
              m_config.sipIp.c_str(), m_sipListeningPort, internalListeningPort());
    return true;
}

void SipGatewayService::shutdown()
{
    m_shuttingDown.store(true, std::memory_order_release);
    if (m_running.exchange(false, std::memory_order_acq_rel)) {
        if (m_sipThread.joinable()) {
            m_sipThread.join();
        }
        boost::system::error_code ec;
        if (m_sipSock.is_open()) {
            m_sipSock.cancel(ec);
            m_sipSock.close(ec);
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        for (auto& q : m_listeners) {
            std::lock_guard<std::mutex> qlock(q->mutex);
            q->closed = true;
            q->cv.notify_all();
        }
    }

    std::vector<std::shared_ptr<CallEntry>> toEnd;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& [id, c] : m_calls) {
            (void)id;
            toEnd.push_back(c);
        }
        m_calls.clear();
    }
    for (auto& c : toEnd) {
        teardownCallResources(c);
    }
    m_internalServer.reset();
}

uint16_t SipGatewayService::internalListeningPort() const
{
    return m_internalServer ? static_cast<uint16_t>(m_internalServer->getListeningPort()) : 0;
}

void SipGatewayService::sendSip(const SipMessage& msg, const boost::asio::ip::udp::endpoint& dst)
{
    if (!m_sipSock.is_open()) {
        return;
    }
    const std::string raw = serializeSipMessage(msg);
    boost::system::error_code ec;
    m_sipSock.send_to(boost::asio::buffer(raw), dst, 0, ec);
}

void SipGatewayService::emitCallEvent(const CallEntry& call, const std::string& state)
{
    owt::sip_gateway::SipCallEvent ev;
    ev.set_callid(call.callId);
    ev.set_roomid(call.roomId);
    ev.set_peeruri(call.peerUri);
    ev.set_state(state);
    ev.set_inboundstreamid(call.inboundStreamId);
    ev.set_internalip(m_config.internalIp);
    ev.set_internalport(internalListeningPort());

    std::lock_guard<std::mutex> lock(m_eventMutex);
    for (auto& q : m_listeners) {
        if (q->filterId == "*" || q->filterId == call.roomId || q->filterId == call.callId) {
            std::lock_guard<std::mutex> qlock(q->mutex);
            q->items.push(ev);
            q->cv.notify_one();
        }
    }
}

void SipGatewayService::teardownCallResources(const std::shared_ptr<CallEntry>& call)
{
    if (!call) return;
    if (m_internalServer && !call->inboundStreamId.empty()) {
        m_internalServer->removeSource(call->inboundStreamId);
    }
    if (call->audioClient && call->rtpBridge) {
        call->audioClient->removeAudioDestination(call->rtpBridge.get());
        if (call->sharedClient) call->audioClient->removeVideoDestination(call->rtpBridge.get());
    }
    if (call->videoClient && !call->sharedClient && call->rtpBridge) {
        call->videoClient->removeVideoDestination(call->rtpBridge.get());
    }
    call->audioClient.reset();
    call->videoClient.reset();
    if (call->rtpBridge) {
        call->rtpBridge->stop();
        call->rtpBridge.reset();
    }
    if (call->status == "established" || call->status == "dialing") {
        owt_base::MetricsRegistry::instance().addGauge(
            "owt_sip_calls_active", -1.0, "Active SIP calls");
    }
    call->status = "ended";
}

owt::sip_gateway::SipCallInfo SipGatewayService::toProto(const CallEntry& call) const
{
    owt::sip_gateway::SipCallInfo info;
    info.set_callid(call.callId);
    info.set_roomid(call.roomId);
    info.set_peeruri(call.peerUri);
    info.set_direction(call.direction);
    info.set_status(call.status);
    info.set_inboundstreamid(call.inboundStreamId);
    info.set_internalip(m_config.internalIp);
    info.set_internalport(internalListeningPort());
    if (call.rtpBridge) {
        info.set_rtppacketsin(call.rtpBridge->packetsIn());
        info.set_rtppacketsout(call.rtpBridge->packetsOut());
    }
    return info;
}

void SipGatewayService::sipReceiveLoop()
{
    std::vector<char> buf(65536);
    while (m_running.load(std::memory_order_acquire)) {
        struct pollfd pfd{};
        pfd.fd = m_sipSock.native_handle();
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, 50);
        if (pr <= 0 || !(pfd.revents & POLLIN)) {
            continue;
        }
        boost::asio::ip::udp::endpoint sender;
        boost::system::error_code ec;
        const size_t n = m_sipSock.receive_from(boost::asio::buffer(buf), sender, 0, ec);
        if (ec) {
            if (!m_running.load(std::memory_order_acquire)) break;
            continue;
        }
        handleIncomingSip(std::string(buf.data(), n), sender);
    }
}

void SipGatewayService::handleIncomingSip(const std::string& raw,
                                          const boost::asio::ip::udp::endpoint& sender)
{
    auto parsed = parseSipMessage(raw);
    if (!parsed) {
        return;
    }
    const auto& msg = *parsed;
    if (!msg.isRequest) {
        handleIncomingResponse(msg, sender);
        return;
    }

    if (msg.method == "OPTIONS") {
        SipMessage rep;
        rep.isRequest = false;
        rep.statusCode = 200;
        rep.reasonPhrase = "OK";
        rep.setHeader("Via", msg.getHeader("Via"));
        rep.setHeader("From", msg.getHeader("From"));
        rep.setHeader("To", msg.getHeader("To"));
        rep.setHeader("Call-ID", msg.getHeader("Call-ID"));
        rep.setHeader("CSeq", msg.getHeader("CSeq"));
        rep.setHeader("Allow", "INVITE, ACK, BYE, CANCEL, OPTIONS");
        sendSip(rep, sender);
    } else if (msg.method == "INVITE") {
        handleIncomingInvite(msg, sender);
    } else if (msg.method == "BYE") {
        handleIncomingBye(msg, sender);
    } else if (msg.method == "CANCEL") {
        SipMessage rep;
        rep.isRequest = false;
        rep.statusCode = 200;
        rep.reasonPhrase = "OK";
        rep.setHeader("Via", msg.getHeader("Via"));
        rep.setHeader("From", msg.getHeader("From"));
        rep.setHeader("To", msg.getHeader("To"));
        rep.setHeader("Call-ID", msg.getHeader("Call-ID"));
        rep.setHeader("CSeq", msg.getHeader("CSeq"));
        sendSip(rep, sender);
    }
}

void SipGatewayService::handleIncomingInvite(const SipMessage& msg,
                                             const boost::asio::ip::udp::endpoint& sender)
{
    const std::string callId = msg.getHeader("Call-ID").empty()
                                   ? ("sip_in_" + std::to_string(m_idCounter.fetch_add(1)))
                                   : msg.getHeader("Call-ID");

    // Send 100 Trying
    {
        SipMessage trying;
        trying.isRequest = false;
        trying.statusCode = 100;
        trying.reasonPhrase = "Trying";
        trying.setHeader("Via", msg.getHeader("Via"));
        trying.setHeader("From", msg.getHeader("From"));
        trying.setHeader("To", msg.getHeader("To"));
        trying.setHeader("Call-ID", callId);
        trying.setHeader("CSeq", msg.getHeader("CSeq"));
        sendSip(trying, sender);
    }

    auto call = std::make_shared<CallEntry>();
    call->callId = callId;
    call->peerUri = msg.getHeader("From");
    call->direction = "inbound";
    call->status = "established";
    call->inboundStreamId = "sip_in_" + std::to_string(m_idCounter.fetch_add(1));
    call->fromHeader = msg.getHeader("To");
    call->toHeader = msg.getHeader("From");
    call->peerSigEp = sender;

    // Bind account room if available
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_accounts.empty()) {
            call->roomId = m_accounts.begin()->second.roomId;
        }
    }

    const SipSdpInfo offer = parseSipSdp(msg.body);
    call->rtpBridge = std::make_unique<SipRtpBridge>(m_config.sipIp);
    if (!call->rtpBridge->bind()) {
        SipMessage err;
        err.isRequest = false;
        err.statusCode = 500;
        err.reasonPhrase = "Server Internal Error";
        err.setHeader("Via", msg.getHeader("Via"));
        err.setHeader("From", msg.getHeader("From"));
        err.setHeader("To", msg.getHeader("To"));
        err.setHeader("Call-ID", callId);
        err.setHeader("CSeq", msg.getHeader("CSeq"));
        sendSip(err, sender);
        return;
    }

    const std::string remoteIp =
        offer.connectionIp.empty() ? sender.address().to_string() : offer.connectionIp;
    call->rtpBridge->setRemote(remoteIp, offer.audioPort, offer.videoPort);
    call->rtpBridge->start();
    if (m_internalServer) {
        m_internalServer->addSource(call->inboundStreamId, call->rtpBridge.get());
    }

    const std::string answerSdp = buildSipSdp(
        m_config.sipIp,
        offer.audioPort > 0 ? call->rtpBridge->localAudioPort() : 0,
        offer.videoPort > 0 ? call->rtpBridge->localVideoPort() : 0);

    std::string toHdr = msg.getHeader("To");
    if (toHdr.find("tag=") == std::string::npos) {
        toHdr += ";tag=owt" + std::to_string(m_idCounter.fetch_add(1));
    }
    call->fromHeader = toHdr;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_calls[callId] = call;
    }
    owt_base::MetricsRegistry::instance().incrementCounter(
        "owt_sip_calls_total", 1.0, "Total SIP calls handled");
    owt_base::MetricsRegistry::instance().addGauge(
        "owt_sip_calls_active", 1.0, "Active SIP calls");

    SipMessage ok;
    ok.isRequest = false;
    ok.statusCode = 200;
    ok.reasonPhrase = "OK";
    ok.setHeader("Via", msg.getHeader("Via"));
    ok.setHeader("From", msg.getHeader("From"));
    ok.setHeader("To", toHdr);
    ok.setHeader("Call-ID", callId);
    ok.setHeader("CSeq", msg.getHeader("CSeq"));
    ok.setHeader("Contact", "<sip:owt@" + m_config.sipIp + ":" + std::to_string(m_sipListeningPort) + ">");
    ok.setHeader("Content-Type", "application/sdp");
    ok.body = answerSdp;
    sendSip(ok, sender);

    emitCallEvent(*call, "established");
    ELOG_INFO("Inbound SIP call established id=%s stream=%s",
              callId.c_str(), call->inboundStreamId.c_str());
}

void SipGatewayService::handleIncomingBye(const SipMessage& msg,
                                          const boost::asio::ip::udp::endpoint& sender)
{
    const std::string callId = msg.getHeader("Call-ID");
    std::shared_ptr<CallEntry> call;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_calls.find(callId);
        if (it != m_calls.end()) {
            call = it->second;
            m_calls.erase(it);
        }
    }

    SipMessage ok;
    ok.isRequest = false;
    ok.statusCode = 200;
    ok.reasonPhrase = "OK";
    ok.setHeader("Via", msg.getHeader("Via"));
    ok.setHeader("From", msg.getHeader("From"));
    ok.setHeader("To", msg.getHeader("To"));
    ok.setHeader("Call-ID", callId);
    ok.setHeader("CSeq", msg.getHeader("CSeq"));
    sendSip(ok, sender);

    if (call) {
        teardownCallResources(call);
        emitCallEvent(*call, "ended");
    }
}

void SipGatewayService::handleIncomingResponse(const SipMessage& msg,
                                               const boost::asio::ip::udp::endpoint& /*sender*/)
{
    const std::string callId = msg.getHeader("Call-ID");
    std::shared_ptr<CallEntry> call;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_calls.find(callId);
        if (it == m_calls.end()) {
            return;
        }
        call = it->second;
    }

    if (msg.statusCode >= 200) {
        std::lock_guard<std::mutex> wl(call->waitMutex);
        call->answerCode = msg.statusCode;
        call->answerSdp = msg.body;
        call->answerToHeader = msg.getHeader("To");
        call->answerReceived = true;
        call->waitCv.notify_all();
    }
}

grpc::Status SipGatewayService::RegisterAccount(
    grpc::ServerContext* /*context*/,
    const owt::sip_gateway::SipRegisterRequest* request,
    owt::sip_gateway::SipAccountStatus* response)
{
    if (request->sipserver().empty() || request->username().empty()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "sipServer and username are required");
    }
    const std::string id = request->id().empty()
                               ? ("sip_acc_" + std::to_string(m_idCounter.fetch_add(1)))
                               : request->id();
    const uint16_t port = request->sipport() > 0 ? static_cast<uint16_t>(request->sipport()) : 5060;
    const std::string uri = "sip:" + request->username() + "@" + request->sipserver() +
                            ":" + std::to_string(port);

    AccountEntry acc;
    acc.id = id;
    acc.sipServer = request->sipserver();
    acc.sipPort = port;
    acc.username = request->username();
    acc.password = request->password();
    acc.displayName = request->displayname();
    acc.roomId = request->roomid();
    acc.sipUri = uri;
    acc.status = "registered";

    // Send UDP REGISTER
    try {
        const auto dst = boost::asio::ip::udp::endpoint(
            boost::asio::ip::make_address(acc.sipServer), acc.sipPort);
        SipMessage reg;
        reg.isRequest = true;
        reg.method = "REGISTER";
        reg.requestUri = "sip:" + acc.sipServer + ":" + std::to_string(acc.sipPort);
        reg.setHeader("Via", "SIP/2.0/UDP " + m_config.sipIp + ":" +
                                 std::to_string(m_sipListeningPort) + ";branch=z9hG4bKreg" + id);
        reg.setHeader("From", "<" + uri + ">;tag=reg" + id);
        reg.setHeader("To", "<" + uri + ">");
        reg.setHeader("Call-ID", "reg-" + id + "@" + m_config.sipIp);
        reg.setHeader("CSeq", "1 REGISTER");
        reg.setHeader("Contact", "<sip:" + acc.username + "@" + m_config.sipIp + ":" +
                                     std::to_string(m_sipListeningPort) + ">");
        reg.setHeader("Expires", "3600");
        sendSip(reg, dst);
    } catch (...) {
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_accounts[id] = acc;
    }

    response->set_id(id);
    response->set_sipuri(uri);
    response->set_status("registered");
    response->set_roomid(acc.roomId);
    return grpc::Status::OK;
}

grpc::Status SipGatewayService::UnregisterAccount(
    grpc::ServerContext* /*context*/,
    const owt::IdRequest* request,
    owt::SimpleReply* response)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_accounts.erase(request->id()) == 0) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "SIP account not found");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status SipGatewayService::MakeCall(
    grpc::ServerContext* /*context*/,
    const owt::sip_gateway::SipMakeCallRequest* request,
    owt::sip_gateway::SipCallInfo* response)
{
    auto uri = parseSipUri(request->peeruri());
    if (!uri) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "Invalid peerUri");
    }

    const std::string callId = request->callid().empty()
                                   ? ("sip_out_" + std::to_string(m_idCounter.fetch_add(1)))
                                   : request->callid();
    auto call = std::make_shared<CallEntry>();
    call->callId = callId;
    call->roomId = request->roomid();
    call->peerUri = request->peeruri();
    call->direction = "outbound";
    call->status = "dialing";
    call->inboundStreamId = "sip_in_" + callId;
    call->fromHeader = "<sip:owt@" + m_config.sipIp + ":" + std::to_string(m_sipListeningPort) +
                       ">;tag=owt" + callId;
    call->toHeader = "<" + request->peeruri() + ">";

    try {
        call->peerSigEp = boost::asio::ip::udp::endpoint(
            boost::asio::ip::make_address(uri->host), uri->port);
    } catch (const std::exception& ex) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, ex.what());
    }

    call->rtpBridge = std::make_unique<SipRtpBridge>(m_config.sipIp);
    if (!call->rtpBridge->bind()) {
        return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to bind RTP UDP sockets");
    }

    const bool hasAudioSrc = request->has_audiosource() && !request->audiosource().id().empty() &&
                             request->audiosource().port() > 0;
    const bool hasVideoSrc = request->has_videosource() && !request->videosource().id().empty() &&
                             request->videosource().port() > 0;
    const std::string offerSdp = buildSipSdp(
        m_config.sipIp,
        (request->audioin() || hasAudioSrc) ? call->rtpBridge->localAudioPort() : 0,
        (request->videoin() || hasVideoSrc) ? call->rtpBridge->localVideoPort() : 0);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_calls[callId] = call;
    }
    owt_base::MetricsRegistry::instance().incrementCounter(
        "owt_sip_calls_total", 1.0, "Total SIP calls handled");
    owt_base::MetricsRegistry::instance().addGauge(
        "owt_sip_calls_active", 1.0, "Active SIP calls");

    SipMessage invite;
    invite.isRequest = true;
    invite.method = "INVITE";
    invite.requestUri = request->peeruri();
    invite.setHeader("Via", "SIP/2.0/UDP " + m_config.sipIp + ":" +
                                std::to_string(m_sipListeningPort) + ";branch=z9hG4bK" + callId);
    invite.setHeader("From", call->fromHeader);
    invite.setHeader("To", call->toHeader);
    invite.setHeader("Call-ID", callId);
    invite.setHeader("CSeq", "1 INVITE");
    invite.setHeader("Contact", "<sip:owt@" + m_config.sipIp + ":" +
                                    std::to_string(m_sipListeningPort) + ">");
    invite.setHeader("Content-Type", "application/sdp");
    invite.body = offerSdp;
    sendSip(invite, call->peerSigEp);

    bool ok = false;
    int code = 0;
    std::string answerSdp;
    std::string answerTo;
    {
        std::unique_lock<std::mutex> wl(call->waitMutex);
        call->waitCv.wait_for(wl, std::chrono::seconds(5), [&] { return call->answerReceived; });
        ok = call->answerReceived && call->answerCode >= 200 && call->answerCode < 300;
        code = call->answerCode;
        answerSdp = call->answerSdp;
        answerTo = call->answerToHeader;
    }

    if (!ok) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_calls.erase(callId);
        }
        teardownCallResources(call);
        return grpc::Status(grpc::StatusCode::UNAVAILABLE,
                            "SIP INVITE failed with code " + std::to_string(code));
    }

    if (!answerTo.empty()) {
        call->toHeader = answerTo;
    }
    const SipSdpInfo ans = parseSipSdp(answerSdp);
    const std::string remoteIp =
        ans.connectionIp.empty() ? call->peerSigEp.address().to_string() : ans.connectionIp;
    call->rtpBridge->setRemote(remoteIp, ans.audioPort, ans.videoPort);
    call->rtpBridge->start();
    if (m_internalServer) {
        m_internalServer->addSource(call->inboundStreamId, call->rtpBridge.get());
    }

    // Wire outbound room media -> RTP bridge
    const bool shared =
        hasAudioSrc && hasVideoSrc && sameSource(request->audiosource(), request->videosource());
    call->sharedClient = shared;
    auto makeClient = [&](const owt::sip_gateway::InternalSource& src) {
        const std::string ca = src.tlscafile().empty() ? m_config.tlsCaFile : src.tlscafile();
        return std::make_unique<owt_base::InternalClient>(
            src.id(), "tcp", src.ip(), static_cast<unsigned int>(src.port()),
            &g_noopClientListener, src.usetls(), ca);
    };
    if (shared) {
        call->audioClient = makeClient(request->audiosource());
        call->audioClient->addAudioDestination(call->rtpBridge.get());
        call->audioClient->addVideoDestination(call->rtpBridge.get());
    } else {
        if (hasAudioSrc) {
            call->audioClient = makeClient(request->audiosource());
            call->audioClient->addAudioDestination(call->rtpBridge.get());
        }
        if (hasVideoSrc) {
            call->videoClient = makeClient(request->videosource());
            call->videoClient->addVideoDestination(call->rtpBridge.get());
        }
    }

    // Send ACK
    SipMessage ack;
    ack.isRequest = true;
    ack.method = "ACK";
    ack.requestUri = request->peeruri();
    ack.setHeader("Via", "SIP/2.0/UDP " + m_config.sipIp + ":" +
                             std::to_string(m_sipListeningPort) + ";branch=z9hG4bKack" + callId);
    ack.setHeader("From", call->fromHeader);
    ack.setHeader("To", call->toHeader);
    ack.setHeader("Call-ID", callId);
    ack.setHeader("CSeq", "1 ACK");
    sendSip(ack, call->peerSigEp);

    call->status = "established";
    emitCallEvent(*call, "established");
    *response = toProto(*call);
    return grpc::Status::OK;
}

grpc::Status SipGatewayService::EndCall(
    grpc::ServerContext* /*context*/,
    const owt::IdRequest* request,
    owt::SimpleReply* response)
{
    std::shared_ptr<CallEntry> call;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_calls.find(request->id());
        if (it == m_calls.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "SIP call not found");
        }
        call = it->second;
        m_calls.erase(it);
    }

    SipMessage bye;
    bye.isRequest = true;
    bye.method = "BYE";
    bye.requestUri = call->peerUri;
    bye.setHeader("Via", "SIP/2.0/UDP " + m_config.sipIp + ":" +
                             std::to_string(m_sipListeningPort) + ";branch=z9hG4bKbye" + call->callId);
    bye.setHeader("From", call->fromHeader);
    bye.setHeader("To", call->toHeader);
    bye.setHeader("Call-ID", call->callId);
    bye.setHeader("CSeq", "2 BYE");
    sendSip(bye, call->peerSigEp);

    teardownCallResources(call);
    emitCallEvent(*call, "ended");
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status SipGatewayService::ListCalls(
    grpc::ServerContext* /*context*/,
    const owt::Empty* /*request*/,
    owt::sip_gateway::SipCallList* response)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [id, call] : m_calls) {
        (void)id;
        *response->add_calls() = toProto(*call);
    }
    return grpc::Status::OK;
}

grpc::Status SipGatewayService::GetInternalAddress(
    grpc::ServerContext* /*context*/,
    const owt::Empty* /*request*/,
    owt::AddressReply* response)
{
    response->set_ip(m_config.internalIp);
    response->set_port(internalListeningPort());
    return grpc::Status::OK;
}

grpc::Status SipGatewayService::ListenToCallEvents(
    grpc::ServerContext* context,
    const owt::IdRequest* request,
    grpc::ServerWriter<owt::sip_gateway::SipCallEvent>* writer)
{
    auto q = std::make_shared<EventQueue>();
    q->filterId = request->id().empty() ? "*" : request->id();
    {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        if (m_shuttingDown.load(std::memory_order_acquire)) {
            return grpc::Status::OK;
        }
        m_listeners.push_back(q);
    }

    while (!context->IsCancelled()) {
        owt::sip_gateway::SipCallEvent ev;
        bool hasItem = false;
        {
            std::unique_lock<std::mutex> qlock(q->mutex);
            q->cv.wait_for(qlock, std::chrono::milliseconds(50), [&] {
                return q->closed || !q->items.empty() || context->IsCancelled();
            });
            if (q->closed && q->items.empty()) break;
            if (!q->items.empty()) {
                ev = std::move(q->items.front());
                q->items.pop();
                hasItem = true;
            }
        }
        if (hasItem && !writer->Write(ev)) break;
    }

    {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        m_listeners.erase(std::remove(m_listeners.begin(), m_listeners.end(), q),
                          m_listeners.end());
    }
    return grpc::Status::OK;
}

} // namespace owt_sip

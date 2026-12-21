// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "PortalServer.h"
#include "WhipWhepHandler.h"

#include <chrono>
#include <cstdlib>
#include <deque>
#include <optional>

#include <boost/asio/dispatch.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <nlohmann/json.hpp>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <Metrics.h>

namespace owt_portal {

DEFINE_LOGGER(PortalServer, "owt.PortalServer");

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace ssl = boost::asio::ssl;
namespace websocket = beast::websocket;
using tcp = boost::asio::ip::tcp;
using json = nlohmann::json;

std::string b64Encode(const std::string& input)
{
    if (input.empty()) {
        return "";
    }
    std::string out(4 * ((input.size() + 2) / 3), '\0');
    const int n = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(out.data()),
        reinterpret_cast<const unsigned char*>(input.data()),
        static_cast<int>(input.size()));
    if (n <= 0) {
        return "";
    }
    out.resize(static_cast<size_t>(n));
    return out;
}

std::optional<std::string> b64Decode(const std::string& input)
{
    std::string clean;
    clean.reserve(input.size());
    for (char c : input) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            clean.push_back(c);
        }
    }
    if (clean.empty() || clean.size() % 4 != 0) {
        return std::nullopt;
    }
    size_t pad = 0;
    if (clean[clean.size() - 1] == '=') ++pad;
    if (clean.size() >= 2 && clean[clean.size() - 2] == '=') ++pad;
    std::string out((clean.size() / 4) * 3, '\0');
    const int n = EVP_DecodeBlock(
        reinterpret_cast<unsigned char*>(out.data()),
        reinterpret_cast<const unsigned char*>(clean.data()),
        static_cast<int>(clean.size()));
    if (n < 0 || static_cast<size_t>(n) < pad) {
        return std::nullopt;
    }
    out.resize(static_cast<size_t>(n) - pad);
    return out;
}

std::string hmacSha256Hex(const std::string& key, const std::string& msg)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int dlen = 0;
    HMAC(EVP_sha256(),
         key.data(), static_cast<int>(key.size()),
         reinterpret_cast<const unsigned char*>(msg.data()), msg.size(),
         digest, &dlen);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(dlen * 2);
    for (unsigned int i = 0; i < dlen; ++i) {
        hex.push_back(kHex[(digest[i] >> 4) & 0x0F]);
        hex.push_back(kHex[digest[i] & 0x0F]);
    }
    return hex;
}

bool splitHostPort(const std::string& addr, std::string& hostOut, uint16_t& portOut)
{
    const size_t colon = addr.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= addr.size()) {
        return false;
    }
    hostOut = addr.substr(0, colon);
    const int p = std::atoi(addr.substr(colon + 1).c_str());
    if (p <= 0 || p > 65535) {
        return false;
    }
    portOut = static_cast<uint16_t>(p);
    return true;
}

json permissionToJson(const owt::conference_agent::Permission& p)
{
    return {
        {"publish", {{"audio", p.publish().audio()}, {"video", p.publish().video()}}},
        {"subscribe", {{"audio", p.subscribe().audio()}, {"video", p.subscribe().video()}}},
    };
}

json participantToJson(const owt::conference_agent::Participant& p)
{
    json j = {{"id", p.id()}, {"user", p.user()}, {"role", p.role()}};
    if (p.has_permission()) {
        j["permission"] = permissionToJson(p.permission());
    }
    return j;
}

json streamToJson(const owt::conference_agent::Stream& s)
{
    json tracks = json::array();
    for (const auto& t : s.media().tracks()) {
        json tj = {{"id", t.id()}, {"type", t.type()}, {"status", t.status()}, {"mid", t.mid()}};
        if (t.has_format()) {
            tj["format"] = {{"codec", t.format().codec()}};
        }
        tracks.push_back(std::move(tj));
    }
    json inViews = json::array();
    for (const auto& v : s.info().inviews()) {
        inViews.push_back(v);
    }
    return {
        {"id", s.id()},
        {"type", s.type()},
        {"media", {{"tracks", tracks}}},
        {"info", {{"owner", s.info().owner()},
                  {"type", s.info().type()},
                  {"inViews", inViews},
                  {"label", s.info().label()}}},
    };
}

json joinReplyToJson(const owt::conference_agent::JoinReply& rep)
{
    json participants = json::array();
    for (const auto& p : rep.room().participants()) {
        participants.push_back(participantToJson(p));
    }
    json streams = json::array();
    for (const auto& s : rep.room().streams()) {
        streams.push_back(streamToJson(s));
    }
    json views = json::array();
    for (const auto& v : rep.room().views()) {
        views.push_back(v);
    }
    return {
        {"permission", permissionToJson(rep.permission())},
        {"room", {
            {"id", rep.room().id()},
            {"views", views},
            {"participants", participants},
            {"streams", streams},
        }},
    };
}

} // namespace

// ---------- WsSession ----------

class PortalServer::WsSession : public std::enable_shared_from_this<PortalServer::WsSession> {
public:
    using PlainWs = websocket::stream<beast::tcp_stream>;
    using SslWs = websocket::stream<beast::ssl_stream<beast::tcp_stream>>;

    WsSession(beast::tcp_stream stream, PortalServer* owner)
        : m_plainWs(std::make_unique<PlainWs>(std::move(stream)))
        , m_strand(boost::asio::make_strand(owner->m_ioc))
        , m_owner(owner)
    {
        owt_base::MetricsRegistry::instance().incrementCounter(
            "owt_portal_ws_connections_total", 1.0, "Total WebSocket connections accepted");
        owt_base::MetricsRegistry::instance().addGauge(
            "owt_portal_ws_connections_active", 1.0, "Currently active WebSocket connections");
    }

    WsSession(beast::ssl_stream<beast::tcp_stream> stream, PortalServer* owner)
        : m_sslWs(std::make_unique<SslWs>(std::move(stream)))
        , m_strand(boost::asio::make_strand(owner->m_ioc))
        , m_owner(owner)
    {
        owt_base::MetricsRegistry::instance().incrementCounter(
            "owt_portal_ws_connections_total", 1.0, "Total WebSocket connections accepted");
        owt_base::MetricsRegistry::instance().addGauge(
            "owt_portal_ws_connections_active", 1.0, "Currently active WebSocket connections");
    }

    ~WsSession()
    {
        decrementActiveGaugeOnce();
        stopNotificationThread();
    }

    void accept(http::request<http::string_body> req)
    {
        auto onAccepted = boost::asio::bind_executor(
            m_strand,
            [self = shared_from_this()](beast::error_code ec) {
                if (!ec) {
                    self->doRead();
                }
            });
        if (m_sslWs) {
            m_sslWs->set_option(websocket::stream_base::timeout::suggested(beast::role_type::server));
            m_sslWs->text(true);
            m_sslWs->async_accept(req, std::move(onAccepted));
        } else {
            m_plainWs->set_option(websocket::stream_base::timeout::suggested(beast::role_type::server));
            m_plainWs->text(true);
            m_plainWs->async_accept(req, std::move(onAccepted));
        }
    }

    void sendText(std::string payload)
    {
        if (m_closed.load(std::memory_order_acquire)) {
            return;
        }
        boost::asio::post(
            m_strand,
            [self = shared_from_this(), msg = std::move(payload)]() mutable {
                if (self->m_closed.load(std::memory_order_acquire)) {
                    return;
                }
                self->m_writeQueue.push_back(std::move(msg));
                if (!self->m_writing) {
                    self->doWrite();
                }
            });
    }

    void closeFromServer()
    {
        if (m_closed.exchange(true, std::memory_order_acq_rel)) {
            stopNotificationThread();
            return;
        }
        stopNotificationThread();
        leaveIfJoined();
        beast::error_code ec;
        if (m_sslWs) {
            auto& sock = beast::get_lowest_layer(*m_sslWs).socket();
            sock.shutdown(tcp::socket::shutdown_both, ec);
            sock.close(ec);
        } else if (m_plainWs) {
            m_plainWs->next_layer().socket().shutdown(tcp::socket::shutdown_both, ec);
            m_plainWs->next_layer().socket().close(ec);
        }
    }

private:
    void doRead()
    {
        if (m_closed.load(std::memory_order_acquire)) {
            return;
        }
        m_readBuffer.consume(m_readBuffer.size());
        auto onRead = boost::asio::bind_executor(
            m_strand,
            [self = shared_from_this()](beast::error_code ec, std::size_t) {
                if (ec) {
                    self->m_closed.store(true, std::memory_order_release);
                    self->cancelNotificationContext();
                    self->leaveIfJoined();
                    return;
                }
                const std::string text = beast::buffers_to_string(self->m_readBuffer.data());
                self->handleMessage(text);
                self->doRead();
            });
        if (m_sslWs) {
            m_sslWs->async_read(m_readBuffer, std::move(onRead));
        } else {
            m_plainWs->async_read(m_readBuffer, std::move(onRead));
        }
    }

    void doWrite()
    {
        if (m_writeQueue.empty() || m_closed.load(std::memory_order_acquire)) {
            m_writing = false;
            return;
        }
        m_writing = true;
        auto onWrite = boost::asio::bind_executor(
            m_strand,
            [self = shared_from_this()](beast::error_code ec, std::size_t) {
                if (!self->m_writeQueue.empty()) {
                    self->m_writeQueue.pop_front();
                }
                if (ec || self->m_closed.load(std::memory_order_acquire)) {
                    self->m_writing = false;
                    return;
                }
                self->doWrite();
            });
        if (m_sslWs) {
            m_sslWs->async_write(boost::asio::buffer(m_writeQueue.front()), std::move(onWrite));
        } else {
            m_plainWs->async_write(boost::asio::buffer(m_writeQueue.front()), std::move(onWrite));
        }
    }

    void sendReply(const json& reqId, const json& data)
    {
        json reply = {{"status", "ok"}, {"data", data}};
        if (!reqId.is_null()) {
            reply["id"] = reqId;
        }
        sendText(reply.dump());
    }

    void sendError(const json& reqId, const std::string& error)
    {
        json reply = {{"status", "error"}, {"error", error}};
        if (!reqId.is_null()) {
            reply["id"] = reqId;
        }
        sendText(reply.dump());
    }

    void startNotificationThread(const std::string& confEndpoint, const std::string& participantId)
    {
        stopNotificationThread();
        auto ctx = std::make_unique<grpc::ClientContext>();
        grpc::ClientContext* rawCtx = ctx.get();
        auto ch = m_owner->getOrCreateChannel(confEndpoint);
        std::weak_ptr<WsSession> weakSelf = shared_from_this();

        std::thread t([weakSelf, ch, participantId, rawCtx] {
            auto stub = owt::conference_agent::ConferenceAgent::NewStub(ch);
            owt::IdRequest req;
            req.set_id(participantId);
            auto reader = stub->ListenToNotifications(rawCtx, req);
            owt::conference_agent::SignalingNotification notif;
            while (reader->Read(&notif)) {
                auto self = weakSelf.lock();
                if (!self) {
                    break;
                }
                json payload = json::parse(notif.data(), nullptr, false);
                json push = {
                    {"event", notif.name()},
                    {"data", payload.is_discarded() ? json(notif.data()) : payload},
                };
                if (notif.has_from()) {
                    push["from"] = notif.from();
                }
                self->sendText(push.dump());
            }
            (void)reader->Finish();
        });

        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_notifyCtx = std::move(ctx);
        m_notifyThread = std::move(t);
    }

    void cancelNotificationContext()
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (m_notifyCtx) {
            m_notifyCtx->TryCancel();
        }
    }

    void stopNotificationThread()
    {
        std::thread toJoin;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (m_notifyCtx) {
                m_notifyCtx->TryCancel();
            }
            if (m_notifyThread.joinable()) {
                toJoin = std::move(m_notifyThread);
            }
        }
        if (toJoin.joinable() && toJoin.get_id() != std::this_thread::get_id()) {
            toJoin.join();
        }
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_notifyCtx.reset();
    }

    void decrementActiveGaugeOnce()
    {
        if (!m_activeGaugeDecremented.exchange(true, std::memory_order_acq_rel)) {
            owt_base::MetricsRegistry::instance().addGauge(
                "owt_portal_ws_connections_active", -1.0, "Currently active WebSocket connections");
        }
    }

    void leaveIfJoined()
    {
        std::string confEp;
        std::string pid;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (!m_loggedIn) {
                return;
            }
            m_loggedIn = false;
            confEp = std::move(m_confEndpoint);
            pid = std::move(m_participantId);
        }
        owt_base::MetricsRegistry::instance().addGauge(
            "owt_portal_logged_in_participants", -1.0, "Currently logged in participants");
        if (!confEp.empty() && !pid.empty()) {
            auto stub = m_owner->conferenceStub(confEp);
            grpc::ClientContext ctx;
            owt::IdRequest req;
            req.set_id(pid);
            owt::SimpleReply rep;
            stub->Leave(&ctx, req, &rep);
        }
    }

    void handleMessage(const std::string& raw)
    {
        owt_base::MetricsRegistry::instance().incrementCounter(
            "owt_portal_ws_messages_total", 1.0, "Total WebSocket JSON messages received");
        auto msg = json::parse(raw, nullptr, false);
        if (msg.is_discarded() || !msg.is_object()) {
            sendError(nullptr, "invalid JSON message");
            return;
        }
        const json reqId = msg.contains("id") ? msg["id"] : json(nullptr);
        const std::string event = msg.value("event", "");
        const json data = msg.contains("data") ? msg["data"] : json::object();

        if (event == "login") {
            handleLogin(reqId, data);
        } else if (event == "relogin") {
            handleRelogin(reqId, data);
        } else if (event == "logout") {
            stopNotificationThread();
            leaveIfJoined();
            sendReply(reqId, json::object());
        } else if (event == "refreshReconnectionTicket") {
            std::string pid, roomId, user, role, confEp;
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                if (!m_loggedIn) {
                    sendError(reqId, "not logged in");
                    return;
                }
                pid = m_participantId;
                roomId = m_roomId;
                user = m_user;
                role = m_role;
                confEp = m_confEndpoint;
            }
            m_owner->saveTicketSession(pid, roomId, user, role, confEp);
            sendReply(reqId, m_owner->makeReconnectionTicket(pid));
        } else if (event == "text") {
            handleText(reqId, data);
        } else if (event == "publish") {
            handlePublish(reqId, data);
        } else if (event == "unpublish") {
            handleUnpublish(reqId, data);
        } else if (event == "subscribe") {
            handleSubscribe(reqId, data);
        } else if (event == "unsubscribe") {
            handleUnsubscribe(reqId, data);
        } else if (event == "soac") {
            handleSoac(reqId, data);
        } else if (event == "stream-control") {
            handleStreamControl(reqId, data);
        } else if (event == "subscription-control") {
            handleSubscriptionControl(reqId, data);
        } else {
            sendError(reqId, "unknown event: " + event);
        }
    }

    void handleLogin(const json& reqId, const json& data)
    {
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (m_loggedIn) {
                sendError(reqId, "already logged in");
                return;
            }
        }
        if (!data.contains("token") || !data["token"].is_string()) {
            sendError(reqId, "missing token");
            return;
        }
        std::string roomId, user, role, err;
        if (!m_owner->verifyToken(data["token"].get<std::string>(), roomId, user, role, err)) {
            sendError(reqId, err);
            return;
        }
        const std::string confEp = m_owner->resolveConferenceEndpoint(roomId, err);
        if (confEp.empty()) {
            sendError(reqId, err);
            return;
        }

        const std::string pid = m_owner->nextParticipantId();
        startNotificationThread(confEp, pid);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::conference_agent::JoinRequest jreq;
        jreq.set_roomid(roomId);
        auto* part = jreq.mutable_participant();
        part->set_id(pid);
        part->set_user(user);
        part->set_role(role);
        part->set_portal(m_owner->m_config.workerId);
        owt::conference_agent::JoinReply jrep;
        auto st = stub->Join(&ctx, jreq, &jrep);
        if (!st.ok()) {
            stopNotificationThread();
            sendError(reqId, st.error_message());
            return;
        }

        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_loggedIn = true;
            m_participantId = pid;
            m_roomId = roomId;
            m_user = user;
            m_role = role;
            m_confEndpoint = confEp;
        }
        m_owner->saveTicketSession(pid, roomId, user, role, confEp);
        owt_base::MetricsRegistry::instance().addGauge(
            "owt_portal_logged_in_participants", 1.0, "Currently logged in participants");

        json out = joinReplyToJson(jrep);
        out["id"] = pid;
        out["user"] = user;
        out["role"] = role;
        out["reconnectionTicket"] = m_owner->makeReconnectionTicket(pid);
        sendReply(reqId, out);
    }

    void handleRelogin(const json& reqId, const json& data)
    {
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (m_loggedIn) {
                sendError(reqId, "already logged in");
                return;
            }
        }
        std::string ticket;
        if (data.is_string()) {
            ticket = data.get<std::string>();
        } else if (data.is_object() && data.contains("ticket") && data["ticket"].is_string()) {
            ticket = data["ticket"].get<std::string>();
        }
        if (ticket.empty()) {
            sendError(reqId, "missing reconnection ticket");
            return;
        }
        std::string pid, err;
        if (!m_owner->verifyReconnectionTicket(ticket, pid, err)) {
            sendError(reqId, err);
            return;
        }
        auto rec = m_owner->lookupTicketSession(pid);
        if (!rec) {
            sendError(reqId, "reconnection session expired or not found");
            return;
        }

        startNotificationThread(rec->confEndpoint, pid);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        auto stub = m_owner->conferenceStub(rec->confEndpoint);
        grpc::ClientContext ctx;
        owt::conference_agent::JoinRequest jreq;
        jreq.set_roomid(rec->roomId);
        auto* part = jreq.mutable_participant();
        part->set_id(pid);
        part->set_user(rec->user);
        part->set_role(rec->role);
        part->set_portal(m_owner->m_config.workerId);
        owt::conference_agent::JoinReply jrep;
        auto st = stub->Join(&ctx, jreq, &jrep);
        if (!st.ok()) {
            stopNotificationThread();
            sendError(reqId, st.error_message());
            return;
        }

        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_loggedIn = true;
            m_participantId = pid;
            m_roomId = rec->roomId;
            m_user = rec->user;
            m_role = rec->role;
            m_confEndpoint = rec->confEndpoint;
        }
        m_owner->saveTicketSession(pid, rec->roomId, rec->user, rec->role, rec->confEndpoint);
        owt_base::MetricsRegistry::instance().incrementCounter(
            "owt_portal_relogins_total", 1.0, "Total successful WebSocket session relogins");
        owt_base::MetricsRegistry::instance().addGauge(
            "owt_portal_logged_in_participants", 1.0, "Currently logged in participants");

        json out = joinReplyToJson(jrep);
        out["id"] = pid;
        out["user"] = rec->user;
        out["role"] = rec->role;
        out["reconnectionTicket"] = m_owner->makeReconnectionTicket(pid);
        sendReply(reqId, out);
    }

    bool getSessionInfo(std::string& pidOut, std::string& confEpOut)
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (!m_loggedIn) {
            return false;
        }
        pidOut = m_participantId;
        confEpOut = m_confEndpoint;
        return true;
    }

    void handleText(const json& reqId, const json& data)
    {
        std::string pid, confEp;
        if (!getSessionInfo(pid, confEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::conference_agent::TextRequest req;
        req.set_from(pid);
        req.set_to(data.value("to", "all"));
        req.set_message(data.value("message", ""));
        owt::SimpleReply rep;
        auto st = stub->Text(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handlePublish(const json& reqId, const json& data)
    {
        std::string pid, confEp;
        if (!getSessionInfo(pid, confEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        const std::string streamId =
            data.contains("id") && data["id"].is_string() && !data["id"].get<std::string>().empty()
                ? data["id"].get<std::string>()
                : m_owner->nextSessionId("pub_");
        std::string transportId = "tr-" + streamId;
        if (data.contains("transport") && data["transport"].is_object() &&
            data["transport"].contains("id") && data["transport"]["id"].is_string()) {
            transportId = data["transport"]["id"].get<std::string>();
        }

        owt::conference_agent::RoomPublish req;
        req.set_participantid(pid);
        req.set_streamid(streamId);
        auto* pubInfo = req.mutable_pubinfo();
        pubInfo->set_type(data.value("type", "webrtc"));
        pubInfo->set_transportid(transportId);
        if (data.contains("media") && data["media"].is_object()) {
            const auto& m = data["media"];
            if (m.contains("tracks") && m["tracks"].is_array()) {
                for (const auto& t : m["tracks"]) {
                    auto* pt = pubInfo->mutable_media()->add_tracks();
                    pt->set_type(t.value("type", "video"));
                    if (t.contains("mid") && t["mid"].is_string()) {
                        pt->set_mid(t["mid"].get<std::string>());
                    }
                    if (t.contains("format") && t["format"].is_object()) {
                        pt->mutable_format()->set_codec(t["format"].value("codec", ""));
                    }
                }
            }
            if (m.contains("audio") && m["audio"].is_object()) {
                pubInfo->mutable_media()->mutable_audio()->set_codec(
                    m["audio"].value("codec", "opus_48000_2"));
            }
            if (m.contains("video") && m["video"].is_object()) {
                pubInfo->mutable_media()->mutable_video()->set_codec(
                    m["video"].value("codec", "vp8"));
            }
        }

        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::SimpleReply rep;
        auto st = stub->Publish(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json{{"id", streamId}, {"transportId", transportId}});
    }

    void handleUnpublish(const json& reqId, const json& data)
    {
        std::string pid, confEp;
        if (!getSessionInfo(pid, confEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::conference_agent::EndRequest req;
        req.set_participantid(pid);
        req.set_sessionid(data.value("id", ""));
        owt::SimpleReply rep;
        auto st = stub->Unpublish(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handleSubscribe(const json& reqId, const json& data)
    {
        std::string pid, confEp;
        if (!getSessionInfo(pid, confEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        const std::string subId =
            data.contains("id") && data["id"].is_string() && !data["id"].get<std::string>().empty()
                ? data["id"].get<std::string>()
                : m_owner->nextSessionId("sub_");
        std::string transportId = "tr-" + subId;
        if (data.contains("transport") && data["transport"].is_object() &&
            data["transport"].contains("id") && data["transport"]["id"].is_string()) {
            transportId = data["transport"]["id"].get<std::string>();
        }

        owt::conference_agent::RoomSubscribe req;
        req.set_participantid(pid);
        req.set_subscriptionid(subId);
        auto* subInfo = req.mutable_subinfo();
        subInfo->set_type(data.value("type", "webrtc"));
        subInfo->set_transportid(transportId);
        if (data.contains("media") && data["media"].is_object()) {
            const auto& m = data["media"];
            if (m.contains("audio") && m["audio"].is_object()) {
                subInfo->mutable_media()->mutable_audio()->set_from(
                    m["audio"].value("from", ""));
            }
            if (m.contains("video") && m["video"].is_object()) {
                subInfo->mutable_media()->mutable_video()->set_from(
                    m["video"].value("from", ""));
            }
            if (m.contains("tracks") && m["tracks"].is_array()) {
                for (const auto& t : m["tracks"]) {
                    auto* pt = subInfo->mutable_media()->add_tracks();
                    pt->set_type(t.value("type", "video"));
                    if (t.contains("from") && t["from"].is_string()) {
                        pt->set_from(t["from"].get<std::string>());
                    }
                }
            }
        }

        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::SimpleReply rep;
        auto st = stub->Subscribe(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json{{"id", subId}, {"transportId", transportId}});
    }

    void handleUnsubscribe(const json& reqId, const json& data)
    {
        std::string pid, confEp;
        if (!getSessionInfo(pid, confEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::conference_agent::EndRequest req;
        req.set_participantid(pid);
        req.set_sessionid(data.value("id", ""));
        owt::SimpleReply rep;
        auto st = stub->Unsubscribe(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handleSoac(const json& reqId, const json& data)
    {
        std::string pid, confEp;
        if (!getSessionInfo(pid, confEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        owt::conference_agent::SignalingRequest req;
        req.set_id(data.value("id", ""));
        if (data.contains("signaling") && data["signaling"].is_object()) {
            const auto& sig = data["signaling"];
            auto* out = req.mutable_signaling();
            out->set_type(sig.value("type", ""));
            if (sig.contains("sdp") && sig["sdp"].is_string()) {
                out->set_sdp(sig["sdp"].get<std::string>());
            }
            if (sig.contains("candidate") && sig["candidate"].is_object()) {
                const auto& c = sig["candidate"];
                auto* pc = out->mutable_candidate();
                pc->set_sdpmid(c.value("sdpMid", "0"));
                if (c.contains("sdpMLineIndex")) {
                    if (c["sdpMLineIndex"].is_string()) {
                        pc->set_sdpmlineindex(c["sdpMLineIndex"].get<std::string>());
                    } else if (c["sdpMLineIndex"].is_number_integer()) {
                        pc->set_sdpmlineindex(std::to_string(c["sdpMLineIndex"].get<int>()));
                    }
                }
                pc->set_candidate(c.value("candidate", ""));
            }
        }
        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::SimpleReply rep;
        auto st = stub->OnSessionSignaling(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handleStreamControl(const json& reqId, const json& data)
    {
        std::string pid, confEp;
        if (!getSessionInfo(pid, confEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::conference_agent::ControlRequest req;
        req.set_participantid(pid);
        req.set_sessionid(data.value("id", ""));
        req.set_command(data.dump());
        owt::SimpleReply rep;
        auto st = stub->StreamControl(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handleSubscriptionControl(const json& reqId, const json& data)
    {
        std::string pid, confEp;
        if (!getSessionInfo(pid, confEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->conferenceStub(confEp);
        grpc::ClientContext ctx;
        owt::conference_agent::ControlRequest req;
        req.set_participantid(pid);
        req.set_sessionid(data.value("id", ""));
        req.set_command(data.dump());
        owt::SimpleReply rep;
        auto st = stub->SubscriptionControl(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    std::unique_ptr<PlainWs> m_plainWs;
    std::unique_ptr<SslWs> m_sslWs;
    boost::asio::strand<boost::asio::io_context::executor_type> m_strand;
    beast::flat_buffer m_readBuffer;
    std::deque<std::string> m_writeQueue;
    bool m_writing = false;
    std::atomic<bool> m_closed{false};
    std::atomic<bool> m_activeGaugeDecremented{false};

    std::mutex m_stateMutex;
    bool m_loggedIn = false;
    std::string m_participantId;
    std::string m_roomId;
    std::string m_user;
    std::string m_role;
    std::string m_confEndpoint;
    std::unique_ptr<grpc::ClientContext> m_notifyCtx;
    std::thread m_notifyThread;

    PortalServer* m_owner;
};

// ---------- HttpUpgradeSession ----------

class PortalServer::HttpUpgradeSession
    : public std::enable_shared_from_this<PortalServer::HttpUpgradeSession> {
public:
    HttpUpgradeSession(tcp::socket socket, PortalServer* owner)
        : m_stream(std::move(socket))
        , m_owner(owner)
    {
    }

    void run()
    {
        http::async_read(
            m_stream, m_buffer, m_req,
            [self = shared_from_this()](beast::error_code ec, std::size_t) {
                if (ec) {
                    return;
                }
                if (websocket::is_upgrade(self->m_req)) {
                    auto wsSession = std::make_shared<WsSession>(
                        std::move(self->m_stream), self->m_owner);
                    self->m_owner->registerSession(wsSession);
                    wsSession->accept(std::move(self->m_req));
                    return;
                }
                const std::string target(self->m_req.target());
                if (WhipWhepHandler::isWhipWhepTarget(target)) {
                    if (self->m_req.method() == http::verb::options) {
                        auto res = std::make_shared<http::response<http::string_body>>(
                            WhipWhepHandler::optionsResponse(self->m_req.version()));
                        res->keep_alive(false);
                        http::async_write(
                            self->m_stream, *res,
                            [self, res](beast::error_code, std::size_t) {
                                beast::error_code sec;
                                self->m_stream.socket().shutdown(tcp::socket::shutdown_send, sec);
                            });
                        return;
                    }
                    auto reqCopy = self->m_req;
                    std::thread([self, reqCopy = std::move(reqCopy)]() mutable {
                        auto res = std::make_shared<http::response<http::string_body>>(
                            self->m_owner->m_whipWhep->handleRequest(reqCopy));
                        res->keep_alive(false);
                        boost::asio::post(
                            self->m_owner->m_ioc,
                            [self, res] {
                                http::async_write(
                                    self->m_stream, *res,
                                    [self, res](beast::error_code, std::size_t) {
                                        beast::error_code sec;
                                        self->m_stream.socket().shutdown(tcp::socket::shutdown_send, sec);
                                    });
                            });
                    }).detach();
                    return;
                }
                auto res = std::make_shared<http::response<http::string_body>>();
                res->version(self->m_req.version());
                if (self->m_req.target() == "/metrics") {
                    res->result(http::status::ok);
                    res->set(http::field::content_type,
                             "text/plain; version=0.0.4; charset=utf-8");
                    res->body() = owt_base::MetricsRegistry::instance().renderPrometheus();
                } else if (self->m_req.target() == "/health") {
                    res->result(http::status::ok);
                    res->set(http::field::content_type, "application/json");
                    res->body() = R"({"status":"ok"})";
                } else {
                    res->result(http::status::upgrade_required);
                    res->set(http::field::content_type, "application/json");
                    res->body() = R"({"error":"WebSocket upgrade required"})";
                }
                res->prepare_payload();
                res->keep_alive(false);
                http::async_write(
                    self->m_stream, *res,
                    [self, res](beast::error_code, std::size_t) {
                        beast::error_code sec;
                        self->m_stream.socket().shutdown(tcp::socket::shutdown_send, sec);
                    });
            });
    }

private:
    beast::tcp_stream m_stream;
    beast::flat_buffer m_buffer;
    http::request<http::string_body> m_req;
    PortalServer* m_owner;
};

// ---------- SslHttpUpgradeSession ----------

class PortalServer::SslHttpUpgradeSession
    : public std::enable_shared_from_this<PortalServer::SslHttpUpgradeSession> {
public:
    SslHttpUpgradeSession(tcp::socket socket, ssl::context& ctx, PortalServer* owner)
        : m_stream(std::move(socket), ctx)
        , m_owner(owner)
    {
    }

    void run()
    {
        m_stream.async_handshake(
            ssl::stream_base::server,
            [self = shared_from_this()](beast::error_code ec) {
                if (ec) {
                    return;
                }
                self->doRead();
            });
    }

private:
    void doRead()
    {
        http::async_read(
            m_stream, m_buffer, m_req,
            [self = shared_from_this()](beast::error_code ec, std::size_t) {
                if (ec) {
                    return;
                }
                if (websocket::is_upgrade(self->m_req)) {
                    auto wsSession = std::make_shared<WsSession>(
                        std::move(self->m_stream), self->m_owner);
                    self->m_owner->registerSession(wsSession);
                    wsSession->accept(std::move(self->m_req));
                    return;
                }
                const std::string target(self->m_req.target());
                if (WhipWhepHandler::isWhipWhepTarget(target)) {
                    if (self->m_req.method() == http::verb::options) {
                        auto res = std::make_shared<http::response<http::string_body>>(
                            WhipWhepHandler::optionsResponse(self->m_req.version()));
                        res->keep_alive(false);
                        http::async_write(
                            self->m_stream, *res,
                            [self, res](beast::error_code, std::size_t) {
                                self->m_stream.async_shutdown([self](beast::error_code) {});
                            });
                        return;
                    }
                    auto reqCopy = self->m_req;
                    std::thread([self, reqCopy = std::move(reqCopy)]() mutable {
                        auto res = std::make_shared<http::response<http::string_body>>(
                            self->m_owner->m_whipWhep->handleRequest(reqCopy));
                        res->keep_alive(false);
                        boost::asio::post(
                            self->m_owner->m_ioc,
                            [self, res] {
                                http::async_write(
                                    self->m_stream, *res,
                                    [self, res](beast::error_code, std::size_t) {
                                        self->m_stream.async_shutdown([self](beast::error_code) {});
                                    });
                            });
                    }).detach();
                    return;
                }
                auto res = std::make_shared<http::response<http::string_body>>();
                res->version(self->m_req.version());
                if (self->m_req.target() == "/metrics") {
                    res->result(http::status::ok);
                    res->set(http::field::content_type,
                             "text/plain; version=0.0.4; charset=utf-8");
                    res->body() = owt_base::MetricsRegistry::instance().renderPrometheus();
                } else if (self->m_req.target() == "/health") {
                    res->result(http::status::ok);
                    res->set(http::field::content_type, "application/json");
                    res->body() = R"({"status":"ok"})";
                } else {
                    res->result(http::status::upgrade_required);
                    res->set(http::field::content_type, "application/json");
                    res->body() = R"({"error":"WebSocket upgrade required"})";
                }
                res->prepare_payload();
                res->keep_alive(false);
                http::async_write(
                    self->m_stream, *res,
                    [self, res](beast::error_code, std::size_t) {
                        self->m_stream.async_shutdown([self](beast::error_code) {});
                    });
            });
    }

    beast::ssl_stream<beast::tcp_stream> m_stream;
    beast::flat_buffer m_buffer;
    http::request<http::string_body> m_req;
    PortalServer* m_owner;
};

// ---------- PortalServer ----------

PortalServer::PortalServer(PortalConfig config)
    : m_config(std::move(config))
    , m_whipWhep(std::make_unique<WhipWhepHandler>(this))
{
}

PortalServer::~PortalServer()
{
    stop();
}

bool PortalServer::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return true;
    }

    if (!m_config.tlsCertFile.empty() && !m_config.tlsKeyFile.empty()) {
        try {
            auto ctx = std::make_unique<ssl::context>(ssl::context::tls_server);
            ctx->set_options(ssl::context::default_workarounds |
                             ssl::context::no_sslv2 |
                             ssl::context::no_sslv3 |
                             ssl::context::single_dh_use);
            ctx->use_certificate_chain_file(m_config.tlsCertFile);
            ctx->use_private_key_file(m_config.tlsKeyFile, ssl::context::pem);
            m_sslCtx = std::move(ctx);
        } catch (const std::exception& ex) {
            ELOG_ERROR("Failed to configure WSS TLS context: %s", ex.what());
            m_running.store(false, std::memory_order_release);
            return false;
        }
    }

    try {
        const auto addr = boost::asio::ip::make_address(m_config.wsIp);
        const tcp::endpoint ep(addr, m_config.wsPort);
        m_acceptor = std::make_unique<tcp::acceptor>(m_ioc);
        m_acceptor->open(ep.protocol());
        m_acceptor->set_option(boost::asio::socket_base::reuse_address(true));
        m_acceptor->bind(ep);
        m_acceptor->listen(boost::asio::socket_base::max_listen_connections);
        m_listeningPort.store(m_acceptor->local_endpoint().port(), std::memory_order_release);
    } catch (const std::exception& ex) {
        ELOG_ERROR("Failed to bind Portal WebSocket server %s:%u: %s",
                   m_config.wsIp.c_str(), m_config.wsPort, ex.what());
        m_acceptor.reset();
        m_sslCtx.reset();
        m_running.store(false, std::memory_order_release);
        return false;
    }

    doAccept();
    m_ioThread = std::thread([this] { m_ioc.run(); });
    ELOG_INFO("PortalServer listening on %s://%s:%u",
              m_sslCtx ? "wss" : "ws",
              m_config.wsIp.c_str(), listeningPort());
    return true;
}

void PortalServer::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (m_acceptor) {
        boost::system::error_code ec;
        m_acceptor->close(ec);
    }

    std::vector<std::shared_ptr<WsSession>> active;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        for (auto& w : m_sessions) {
            if (auto s = w.lock()) {
                active.push_back(std::move(s));
            }
        }
        m_sessions.clear();
    }
    for (auto& s : active) {
        s->closeFromServer();
    }
    active.clear();

    m_ioc.stop();
    if (m_ioThread.joinable()) {
        m_ioThread.join();
    }
    m_acceptor.reset();
    m_sslCtx.reset();
    unregisterFromCluster();
}

void PortalServer::doAccept()
{
    if (!m_running.load(std::memory_order_acquire) || !m_acceptor) {
        return;
    }
    m_acceptor->async_accept([this](boost::system::error_code ec, tcp::socket socket) {
        if (!ec) {
            cleanupClosedSessions();
            if (m_sslCtx) {
                std::make_shared<SslHttpUpgradeSession>(std::move(socket), *m_sslCtx, this)->run();
            } else {
                std::make_shared<HttpUpgradeSession>(std::move(socket), this)->run();
            }
        }
        if (m_running.load(std::memory_order_acquire)) {
            doAccept();
        }
    });
}

void PortalServer::registerSession(const std::shared_ptr<WsSession>& session)
{
    std::lock_guard<std::mutex> lock(m_sessionMutex);
    m_sessions.push_back(session);
}

void PortalServer::cleanupClosedSessions()
{
    std::lock_guard<std::mutex> lock(m_sessionMutex);
    m_sessions.erase(
        std::remove_if(m_sessions.begin(), m_sessions.end(),
                       [](const std::weak_ptr<WsSession>& w) { return w.expired(); }),
        m_sessions.end());
}

std::string PortalServer::nextParticipantId()
{
    return "p_" + std::to_string(m_idCounter.fetch_add(1, std::memory_order_relaxed));
}

std::string PortalServer::nextSessionId(const std::string& prefix)
{
    return prefix + std::to_string(m_idCounter.fetch_add(1, std::memory_order_relaxed));
}

std::shared_ptr<grpc::Channel> PortalServer::getOrCreateChannel(const std::string& endpoint)
{
    std::lock_guard<std::mutex> lock(m_grpcMutex);
    auto it = m_channels.find(endpoint);
    if (it != m_channels.end()) {
        return it->second;
    }
    auto ch = grpc::CreateChannel(endpoint, grpc::InsecureChannelCredentials());
    m_channels[endpoint] = ch;
    return ch;
}

owt::cluster_manager::ClusterManager::Stub* PortalServer::clusterStub()
{
    if (m_config.clusterManagerAddress.empty()) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(m_grpcMutex);
    if (!m_clusterStub) {
        auto ch = grpc::CreateChannel(
            m_config.clusterManagerAddress, grpc::InsecureChannelCredentials());
        m_channels[m_config.clusterManagerAddress] = ch;
        m_clusterStub = owt::cluster_manager::ClusterManager::NewStub(ch);
    }
    return m_clusterStub.get();
}

std::unique_ptr<owt::conference_agent::ConferenceAgent::Stub> PortalServer::conferenceStub(
    const std::string& endpoint)
{
    return owt::conference_agent::ConferenceAgent::NewStub(getOrCreateChannel(endpoint));
}

bool PortalServer::registerWithCluster(std::string& errorOut)
{
    if (m_config.clusterManagerAddress.empty()) {
        errorOut = "cluster manager not configured";
        return false;
    }
    if (m_workerClient && m_workerClient->isJoined()) {
        return true;
    }
    owt_cluster::ClusterWorkerClient::Config wc;
    wc.clusterManagerAddress = m_config.clusterManagerAddress;
    wc.workerId = m_config.workerId;
    wc.purpose = "portal";
    wc.ip = m_config.advertiseIp.empty() ? m_config.wsIp : m_config.advertiseIp;
    wc.port = static_cast<int>(listeningPort());
    wc.ssl = (m_sslCtx != nullptr);
    wc.maxLoad = 1.0;
    wc.loadProvider = [this]() {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        const double load = static_cast<double>(m_sessions.size()) / 1000.0;
        return load > 1.0 ? 1.0 : load;
    };
    m_workerClient = std::make_unique<owt_cluster::ClusterWorkerClient>(std::move(wc));
    if (!m_workerClient->start(&errorOut)) {
        m_workerClient->stop();
        m_workerClient.reset();
        return false;
    }
    return true;
}

void PortalServer::unregisterFromCluster()
{
    if (m_workerClient) {
        m_workerClient->stop();
        m_workerClient.reset();
    }
}

std::string PortalServer::resolveConferenceEndpoint(const std::string& roomId,
                                                    std::string& errorOut)
{
    if (auto* stub = clusterStub()) {
        grpc::ClientContext ctx;
        owt::cluster_manager::ScheduleRequest req;
        req.set_purpose("conference");
        req.set_task(roomId);
        req.set_reservetime(60000);
        owt::cluster_manager::JoinInfo rep;
        auto st = stub->Schedule(&ctx, req, &rep);
        if (st.ok()) {
            const int port = rep.info().grpcport() > 0 ? rep.info().grpcport() : rep.info().port();
            if (!rep.info().ip().empty() && port > 0) {
                return rep.info().ip() + ":" + std::to_string(port);
            }
        }
        errorOut = st.error_message();
    }
    if (!m_config.conferenceAddress.empty()) {
        errorOut.clear();
        return m_config.conferenceAddress;
    }
    if (errorOut.empty()) {
        errorOut = "no conference agent available";
    }
    return "";
}

bool PortalServer::verifyToken(const std::string& base64Token,
                               std::string& roomIdOut,
                               std::string& userOut,
                               std::string& roleOut,
                               std::string& errorOut)
{
    if (!m_config.managementApiAddress.empty()) {
        std::string addr = m_config.managementApiAddress;
        bool useTls = m_config.managementApiTls;
        if (addr.rfind("https://", 0) == 0) {
            useTls = true;
            addr = addr.substr(8);
        } else if (addr.rfind("http://", 0) == 0) {
            addr = addr.substr(7);
        }
        std::string host;
        uint16_t port = 0;
        if (!splitHostPort(addr, host, port)) {
            errorOut = "invalid management_api address";
            return false;
        }
        try {
            boost::asio::io_context ioc;
            tcp::resolver resolver(ioc);
            auto results = resolver.resolve(host, std::to_string(port));

            http::request<http::string_body> req{http::verb::post, "/v1/tokens/verify", 11};
            req.set(http::field::host, addr);
            req.set(http::field::content_type, "application/json");
            req.body() = json{{"token", base64Token}}.dump();
            req.prepare_payload();

            beast::flat_buffer buffer;
            http::response<http::string_body> res;

            if (useTls) {
                ssl::context sslCtx(ssl::context::tls_client);
                sslCtx.set_verify_mode(ssl::verify_none);
                beast::ssl_stream<beast::tcp_stream> stream(ioc, sslCtx);
                beast::get_lowest_layer(stream).connect(results);
                stream.handshake(ssl::stream_base::client);
                http::write(stream, req);
                http::read(stream, buffer, res);
                beast::error_code ec;
                stream.shutdown(ec);
            } else {
                beast::tcp_stream stream(ioc);
                stream.connect(results);
                http::write(stream, req);
                http::read(stream, buffer, res);
                beast::error_code ec;
                stream.socket().shutdown(tcp::socket::shutdown_both, ec);
            }

            if (res.result() != http::status::ok) {
                auto errJson = json::parse(res.body(), nullptr, false);
                errorOut = (!errJson.is_discarded() && errJson.contains("error"))
                               ? errJson["error"].get<std::string>()
                               : "token verification rejected";
                return false;
            }
            auto body = json::parse(res.body(), nullptr, false);
            if (body.is_discarded()) {
                errorOut = "invalid verification response";
                return false;
            }
            roomIdOut = body.value("room", "");
            userOut = body.value("user", "");
            roleOut = body.value("role", "presenter");
            return !roomIdOut.empty() && !userOut.empty();
        } catch (const std::exception& ex) {
            errorOut = std::string("token verification error: ") + ex.what();
            return false;
        }
    }

    // Offline HMAC verification fallback when managementApiAddress is unset.
    auto decoded = b64Decode(base64Token);
    if (!decoded) {
        errorOut = "invalid base64 token";
        return false;
    }
    auto obj = json::parse(*decoded, nullptr, false);
    if (obj.is_discarded() || !obj.contains("tokenId") || !obj.contains("host") ||
        !obj.contains("signature")) {
        errorOut = "invalid token JSON";
        return false;
    }
    const std::string tokenId = obj["tokenId"].get<std::string>();
    const std::string host = obj["host"].get<std::string>();
    const std::string providedSig = obj["signature"].get<std::string>();
    const std::string expectedSig =
        b64Encode(hmacSha256Hex(m_config.tokenSigningKey, tokenId + "," + host));
    if (providedSig.size() != expectedSig.size() ||
        CRYPTO_memcmp(providedSig.data(), expectedSig.data(), expectedSig.size()) != 0) {
        errorOut = "invalid token signature";
        return false;
    }
    roomIdOut = obj.value("room", "default-room");
    userOut = obj.value("user", tokenId);
    roleOut = obj.value("role", "presenter");
    return true;
}

std::string PortalServer::makeReconnectionTicket(const std::string& participantId)
{
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const int64_t notAfter = nowMs + static_cast<int64_t>(m_config.reconnectionTicketLifetimeSec) * 1000;
    const std::string toSign =
        participantId + "," + std::to_string(nowMs) + "," + std::to_string(notAfter);
    const std::string sig = b64Encode(hmacSha256Hex(m_config.reconnectionTicketKey, toSign));
    json ticket = {
        {"participantId", participantId},
        {"notBefore", nowMs},
        {"notAfter", notAfter},
        {"signature", sig},
    };
    return b64Encode(ticket.dump());
}

bool PortalServer::verifyReconnectionTicket(const std::string& base64Ticket,
                                            std::string& participantIdOut,
                                            std::string& errorOut)
{
    auto decoded = b64Decode(base64Ticket);
    if (!decoded) {
        errorOut = "invalid reconnection ticket encoding";
        return false;
    }
    auto obj = json::parse(*decoded, nullptr, false);
    if (obj.is_discarded() || !obj.is_object() ||
        !obj.contains("participantId") || !obj["participantId"].is_string() ||
        !obj.contains("notBefore") || !obj["notBefore"].is_number_integer() ||
        !obj.contains("notAfter") || !obj["notAfter"].is_number_integer() ||
        !obj.contains("signature") || !obj["signature"].is_string()) {
        errorOut = "invalid reconnection ticket payload";
        return false;
    }
    const std::string pid = obj["participantId"].get<std::string>();
    const int64_t notBefore = obj["notBefore"].get<int64_t>();
    const int64_t notAfter = obj["notAfter"].get<int64_t>();
    const std::string providedSig = obj["signature"].get<std::string>();

    const std::string toSign =
        pid + "," + std::to_string(notBefore) + "," + std::to_string(notAfter);
    const std::string expectedSig =
        b64Encode(hmacSha256Hex(m_config.reconnectionTicketKey, toSign));
    if (providedSig.size() != expectedSig.size() ||
        CRYPTO_memcmp(providedSig.data(), expectedSig.data(), expectedSig.size()) != 0) {
        errorOut = "invalid reconnection ticket signature";
        return false;
    }

    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (nowMs > notAfter) {
        errorOut = "reconnection ticket expired";
        return false;
    }
    participantIdOut = pid;
    return true;
}

void PortalServer::saveTicketSession(const std::string& participantId,
                                     const std::string& roomId,
                                     const std::string& user,
                                     const std::string& role,
                                     const std::string& confEndpoint)
{
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    TicketSessionRecord rec;
    rec.roomId = roomId;
    rec.user = user;
    rec.role = role;
    rec.confEndpoint = confEndpoint;
    rec.expiresAtMs = nowMs + static_cast<int64_t>(m_config.reconnectionTicketLifetimeSec) * 1000;
    std::lock_guard<std::mutex> lock(m_ticketMutex);
    m_ticketSessions[participantId] = std::move(rec);
}

std::optional<PortalServer::TicketSessionRecord> PortalServer::lookupTicketSession(
    const std::string& participantId)
{
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::lock_guard<std::mutex> lock(m_ticketMutex);
    auto it = m_ticketSessions.find(participantId);
    if (it == m_ticketSessions.end() || nowMs > it->second.expiresAtMs) {
        return std::nullopt;
    }
    return it->second;
}

} // namespace owt_portal

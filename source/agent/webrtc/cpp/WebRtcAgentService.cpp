// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "WebRtcAgentService.h"

#include <chrono>

namespace framedag_webrtc {

DEFINE_LOGGER(WebRtcAgentService, "framedag.WebRtcAgentService");

using namespace std::chrono_literals;

WebRtcAgentService::WebRtcAgentService(WebRtcAgentConfig config)
    : m_config(std::move(config))
    , m_cert(DtlsCertificate::generate())
    , m_internalServer(std::make_unique<framedag_base::InternalServer>(
          "tcp", m_config.internalMinPort, m_config.internalMaxPort, this))
{
    ELOG_INFO("WebRtcAgentService started (internal port=%u)",
              m_internalServer->getListeningPort());
}

WebRtcAgentService::~WebRtcAgentService()
{
    shutdown();
}

void WebRtcAgentService::shutdown()
{
    if (m_shuttingDown.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    {
        std::scoped_lock lock(m_notifyMutex);
        for (auto& q : m_listeners) {
            std::scoped_lock qlock(q->mutex);
            q->closed = true;
            q->cv.notify_all();
        }
        m_listeners.clear();
    }
    std::unordered_map<std::string, std::shared_ptr<WebRtcTransport>> transports;
    std::unordered_map<std::string, LinkState> links;
    {
        std::scoped_lock lock(m_mutex);
        for (auto& [pubId, binding] : m_publications) {
            (void)binding;
            m_internalServer->removeSource(pubId);
        }
        m_publications.clear();
        m_mediaSubscriptions.clear();
        links.swap(m_links);
        transports.swap(m_transports);
    }
    for (auto& [id, link] : links) {
        (void)id;
        for (auto& [src, dest] : link.localLinks) {
            if (src && dest) {
                src->removeAudioDestination(dest);
                src->removeVideoDestination(dest);
                src->removeDataDestination(dest);
            }
        }
    }
    links.clear();
    for (auto& [id, tr] : transports) {
        (void)id;
        tr->close();
    }
    m_internalServer.reset();
}

void WebRtcAgentService::broadcastNotification(const framedag::ProgressNotification& notification)
{
    std::scoped_lock lock(m_notifyMutex);
    for (auto& q : m_listeners) {
        std::scoped_lock qlock(q->mutex);
        if (!q->closed) {
            q->items.push(notification);
            q->cv.notify_one();
        }
    }
}

void WebRtcAgentService::emitTransportProgress(const std::string& transportId,
                                               const framedag::webrtc_agent::SignalingMessage& sig)
{
    framedag::webrtc_agent::TransportProgressData data;
    data.set_transportid(transportId);
    *data.mutable_status() = sig;

    framedag::ProgressNotification notif;
    notif.set_type("webrtc");
    notif.set_name("onTransportProgress");
    notif.mutable_data()->PackFrom(data);
    broadcastNotification(notif);
}

void WebRtcAgentService::emitTrackUpdate(const std::string& transportId,
                                         const framedag::webrtc_agent::TrackUpdateData& data)
{
    framedag::ProgressNotification notif;
    notif.set_type("webrtc");
    notif.set_name("onTrackUpdate");
    notif.mutable_data()->PackFrom(data);
    (void)transportId;
    broadcastNotification(notif);
}

void WebRtcAgentService::emitMediaUpdate(const std::string& trackId,
                                         int width,
                                         int height,
                                         const std::string& /*codec*/)
{
    framedag::MediaUpdateData data;
    data.set_trackid(trackId);
    auto* res = data.mutable_video()->mutable_parameters()->mutable_resolution();
    res->set_width(width);
    res->set_height(height);

    framedag::ProgressNotification notif;
    notif.set_type("webrtc");
    notif.set_name("onMediaUpdate");
    notif.mutable_data()->PackFrom(data);
    broadcastNotification(notif);
}

grpc::Status WebRtcAgentService::CreateTransport(grpc::ServerContext* /*context*/,
                                                 const framedag::webrtc_agent::TransportRequest* request,
                                                 framedag::SimpleReply* response)
{
    const std::string& id = request->id();
    if (id.empty()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "transport id is empty");
    }

    WebRtcTransport::Config cfg;
    cfg.transportId = id;
    cfg.minPort = m_config.webrtcMinPort;
    cfg.maxPort = m_config.webrtcMaxPort;
    cfg.stunServer = m_config.stunServer;
    cfg.stunPort = m_config.stunPort;
    cfg.turnServer = m_config.turnServer;
    cfg.turnPort = m_config.turnPort;
    cfg.turnUsername = m_config.turnUsername;
    cfg.turnPassword = m_config.turnPassword;
    cfg.turnTransport = m_config.turnTransport;
    cfg.includeLoopback = m_config.includeLoopback;
    cfg.cert = m_cert;

    WebRtcTransport::Callbacks cbs;
    cbs.onLocalDescription = [this, id](const std::string& type, const std::string& sdp) {
        framedag::webrtc_agent::SignalingMessage sig;
        sig.set_type(type);
        sig.set_sdp(sdp);
        emitTransportProgress(id, sig);
    };
    cbs.onLocalCandidate = [this, id](const std::string& candidate) {
        framedag::webrtc_agent::SignalingMessage sig;
        sig.set_type("candidate");
        auto* cand = sig.mutable_candidate();
        cand->set_sdpmid("0");
        cand->set_sdpmlineindex("0");
        cand->set_candidate(candidate);
        emitTransportProgress(id, sig);
    };
    cbs.onTransportReady = [this, id]() {
        framedag::webrtc_agent::SignalingMessage sig;
        sig.set_type("ready");
        emitTransportProgress(id, sig);
    };
    cbs.onTransportFailed = [this, id](const std::string& reason) {
        framedag::webrtc_agent::SignalingMessage sig;
        sig.set_type("failed");
        sig.set_reason(reason);
        emitTransportProgress(id, sig);
    };
    cbs.onTrackAdded = [this, id](const TrackInfo& info) {
        framedag::webrtc_agent::TrackUpdateData update;
        update.set_transportid(id);
        update.set_type("TRACK_ADDED");
        update.set_trackid(info.trackId);
        update.set_mid(info.mid);
        update.set_direction(
            (info.localDirection == MediaDirection::RecvOnly) ? "IN" : "OUT");
        if (info.kind == MediaKind::Audio) {
            update.mutable_audio()->set_codec(info.codecName);
        } else {
            update.mutable_video()->set_codec(info.codecName);
        }
        emitTrackUpdate(id, update);
    };
    cbs.onTracksCompleted = [this, id](const std::string& opId) {
        framedag::webrtc_agent::TrackUpdateData update;
        update.set_transportid(id);
        update.set_type("TRACKS_COMPLETED");
        update.set_operationid(opId);
        emitTrackUpdate(id, update);
    };
    cbs.onMediaUpdate = [this](const std::string& trackId, int w, int h, const std::string& codec) {
        emitMediaUpdate(trackId, w, h, codec);
    };

    auto transport = std::make_shared<WebRtcTransport>(std::move(cfg), std::move(cbs));
    {
        std::scoped_lock lock(m_mutex);
        if (m_transports.contains(id)) {
            return grpc::Status(grpc::StatusCode::ALREADY_EXISTS, "transport already exists");
        }
        m_transports.emplace(id, std::move(transport));
    }

    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::DestroyTransport(grpc::ServerContext* /*context*/,
                                                  const framedag::IdRequest* request,
                                                  framedag::SimpleReply* response)
{
    std::shared_ptr<WebRtcTransport> transport;
    std::vector<std::string> pubsToRemove;
    std::vector<std::string> subsToRemove;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_transports.find(request->id());
        if (it == m_transports.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "transport not found");
        }
        transport = std::move(it->second);
        m_transports.erase(it);

        for (auto pit = m_publications.begin(); pit != m_publications.end();) {
            if (pit->second.transportId == request->id()) {
                pubsToRemove.push_back(pit->first);
                pit = m_publications.erase(pit);
            } else {
                ++pit;
            }
        }
        for (auto sit = m_mediaSubscriptions.begin(); sit != m_mediaSubscriptions.end();) {
            if (sit->second.transportId == request->id()) {
                subsToRemove.push_back(sit->first);
                sit = m_mediaSubscriptions.erase(sit);
            } else {
                ++sit;
            }
        }
    }
    for (const auto& pid : pubsToRemove) {
        m_internalServer->removeSource(pid);
    }
    for (const auto& sid : subsToRemove) {
        (void)sid;
    }
    transport->close();
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::ProcessSignaling(grpc::ServerContext* /*context*/,
                                                  const framedag::webrtc_agent::SignalingRequest* request,
                                                  framedag::SimpleReply* response)
{
    std::shared_ptr<WebRtcTransport> transport;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_transports.find(request->id());
        if (it == m_transports.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "transport not found");
        }
        transport = it->second;
    }

    const auto& sig = request->signaling();
    if (sig.type() == "offer") {
        std::string answerSdp;
        if (!transport->processSignalingOffer(sig.sdp(), &answerSdp)) {
            return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "failed to process offer SDP");
        }
        rebindTransportBindings(request->id());
        response->set_message("ok");
        return grpc::Status::OK;
    }
    if (sig.type() == "answer") {
        if (!transport->processSignalingAnswer(sig.sdp())) {
            return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "failed to process answer SDP");
        }
        rebindTransportBindings(request->id());
        response->set_message("ok");
        return grpc::Status::OK;
    }
    if (sig.type() == "candidate") {
        if (sig.has_candidate()) {
            transport->addRemoteCandidate(sig.candidate().candidate());
        }
        response->set_message("ok");
        return grpc::Status::OK;
    }
    if (sig.type() == "removed-candidates") {
        response->set_message("ok");
        return grpc::Status::OK;
    }
    return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "unsupported signaling type");
}

grpc::Status WebRtcAgentService::Publish(grpc::ServerContext* /*context*/,
                                         const framedag::PublishRequest* request,
                                         framedag::PublishReply* response)
{
    const std::string pubId = request->id();
    framedag::webrtc_agent::RequestOption opt;
    if (request->has_option()) {
        request->option().UnpackTo(&opt);
    }

    std::shared_ptr<WebRtcTransport> transport;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_transports.find(opt.transportid());
        if (it == m_transports.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "transport not found for publish");
        }
        transport = it->second;
    }

    std::string mid = "0";
    if (opt.tracks_size() > 0) {
        mid = opt.tracks(0).mid();
    }
    framedag_base::FrameSource* src = transport->getInboundTrackSource(mid);
    {
        std::scoped_lock lock(m_mutex);
        TrackBinding binding;
        binding.id = pubId;
        binding.transportId = opt.transportid();
        binding.mid = mid;
        binding.owner = opt.owner();
        binding.isPublication = true;
        binding.localSource = src;
        m_publications[pubId] = binding;
    }
    if (src) {
        m_internalServer->addSource(pubId, src);
    }

    response->set_id(pubId);
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::Unpublish(grpc::ServerContext* /*context*/,
                                           const framedag::UnpublishRequest* request,
                                           framedag::SimpleReply* response)
{
    bool existed = false;
    {
        std::scoped_lock lock(m_mutex);
        existed = m_publications.erase(request->id()) > 0;
    }
    if (existed && m_internalServer) {
        m_internalServer->removeSource(request->id());
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::Subscribe(grpc::ServerContext* /*context*/,
                                           const framedag::SubscribeRequest* request,
                                           framedag::SubscribeReply* response)
{
    const std::string subId = request->id();
    framedag::webrtc_agent::RequestOption opt;
    if (request->has_option()) {
        request->option().UnpackTo(&opt);
    }

    std::shared_ptr<WebRtcTransport> transport;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_transports.find(opt.transportid());
        if (it == m_transports.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "transport not found for subscribe");
        }
        transport = it->second;
    }

    std::string mid = "0";
    if (opt.tracks_size() > 0) {
        mid = opt.tracks(0).mid();
    }
    framedag_base::FrameDestination* dest = transport->getOutboundTrackDest(mid);
    {
        std::scoped_lock lock(m_mutex);
        TrackBinding binding;
        binding.id = subId;
        binding.transportId = opt.transportid();
        binding.mid = mid;
        binding.isPublication = false;
        binding.localDest = dest;
        m_mediaSubscriptions[subId] = binding;
    }

    response->set_id(subId);
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::Unsubscribe(grpc::ServerContext* /*context*/,
                                             const framedag::UnsubscribeRequest* request,
                                             framedag::SimpleReply* response)
{
    LinkState link;
    framedag_base::FrameDestination* dest = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        auto sit = m_mediaSubscriptions.find(request->id());
        if (sit != m_mediaSubscriptions.end()) {
            dest = sit->second.localDest;
            m_mediaSubscriptions.erase(sit);
        }
        auto lit = m_links.find(request->id());
        if (lit != m_links.end()) {
            link = std::move(lit->second);
            m_links.erase(lit);
        }
    }
    cleanupLink(link, dest);
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::Linkup(grpc::ServerContext* /*context*/,
                                        const framedag::LinkupRequest* request,
                                        framedag::SimpleReply* response)
{
    const std::string subId = request->id();
    framedag_base::FrameDestination* dest = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        auto sit = m_mediaSubscriptions.find(subId);
        if (sit == m_mediaSubscriptions.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "mediaSubscription not found");
        }
        dest = sit->second.localDest;
    }

    std::vector<PendingLink> tracks;
    if (request->has_from()) {
        if (request->from().has_audio()) {
            const auto& t = request->from().audio();
            tracks.push_back(PendingLink{t.id(), t.ip(), t.port(), false});
        }
        if (request->from().has_video()) {
            const auto& t = request->from().video();
            tracks.push_back(PendingLink{t.id(), t.ip(), t.port(), true});
        }
    }

    for (const auto& track : tracks) {
        if (dest) {
            mountLink(subId, dest, track);
        } else if (!track.id.empty()) {
            std::scoped_lock lock(m_mutex);
            m_links[subId].pending.push_back(track);
        }
    }

    response->set_message("ok");
    return grpc::Status::OK;
}

void WebRtcAgentService::mountLink(const std::string& subId,
                                   framedag_base::FrameDestination* dest,
                                   const PendingLink& pendingLink)
{
    if (pendingLink.id.empty() || !dest) {
        return;
    }
    framedag_base::FrameSource* localSrc = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        if (auto pit = m_publications.find(pendingLink.id); pit != m_publications.end()) {
            localSrc = pit->second.localSource;
        }
    }
    if (localSrc) {
        if (pendingLink.isVideo) {
            localSrc->addVideoDestination(dest);
        } else {
            localSrc->addAudioDestination(dest);
        }
        std::scoped_lock lock(m_mutex);
        m_links[subId].localLinks.emplace_back(localSrc, dest);
    } else if (!pendingLink.ip.empty() && pendingLink.port > 0) {
        auto client = std::make_unique<framedag_base::InternalClient>(
            pendingLink.id, "tcp", pendingLink.ip,
            static_cast<unsigned int>(pendingLink.port), nullptr);
        if (pendingLink.isVideo) {
            client->addVideoDestination(dest);
        } else {
            client->addAudioDestination(dest);
        }
        std::scoped_lock lock(m_mutex);
        m_links[subId].remoteClients.push_back(std::move(client));
    } else {
        // Source publication may not have completed signaling yet.
        std::scoped_lock lock(m_mutex);
        m_links[subId].pending.push_back(pendingLink);
    }
}

void WebRtcAgentService::drainPendingLinks()
{
    std::vector<std::pair<std::string, std::vector<PendingLink>>> work;
    {
        std::scoped_lock lock(m_mutex);
        for (auto& [subId, link] : m_links) {
            if (!link.pending.empty()) {
                work.emplace_back(subId, std::move(link.pending));
                link.pending.clear();
            }
        }
    }
    for (const auto& [subId, pending] : work) {
        framedag_base::FrameDestination* dest = nullptr;
        {
            std::scoped_lock lock(m_mutex);
            if (auto sit = m_mediaSubscriptions.find(subId); sit != m_mediaSubscriptions.end()) {
                dest = sit->second.localDest;
            }
        }
        for (const auto& item : pending) {
            if (dest) {
                mountLink(subId, dest, item);
            } else {
                std::scoped_lock lock(m_mutex);
                m_links[subId].pending.push_back(item);
            }
        }
    }
}

void WebRtcAgentService::rebindTransportBindings(const std::string& transportId)
{
    std::shared_ptr<WebRtcTransport> transport;
    std::vector<std::pair<std::string, std::string>> pendingPubs;
    std::vector<std::pair<std::string, std::string>> pendingSubs;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_transports.find(transportId);
        if (it == m_transports.end()) {
            return;
        }
        transport = it->second;
        for (const auto& [id, binding] : m_publications) {
            if (binding.transportId == transportId && binding.localSource == nullptr) {
                pendingPubs.emplace_back(id, binding.mid);
            }
        }
        for (const auto& [id, binding] : m_mediaSubscriptions) {
            if (binding.transportId == transportId && binding.localDest == nullptr) {
                pendingSubs.emplace_back(id, binding.mid);
            }
        }
    }

    for (const auto& [id, mid] : pendingPubs) {
        auto* src = transport->getInboundTrackSource(mid);
        if (!src) {
            continue;
        }
        bool bound = false;
        {
            std::scoped_lock lock(m_mutex);
            if (auto pit = m_publications.find(id);
                pit != m_publications.end() && pit->second.localSource == nullptr) {
                pit->second.localSource = src;
                bound = true;
            }
        }
        if (bound && m_internalServer) {
            m_internalServer->addSource(id, src);
        }
    }

    for (const auto& [id, mid] : pendingSubs) {
        auto* dest = transport->getOutboundTrackDest(mid);
        if (!dest) {
            continue;
        }
        std::scoped_lock lock(m_mutex);
        if (auto sit = m_mediaSubscriptions.find(id);
            sit != m_mediaSubscriptions.end() && sit->second.localDest == nullptr) {
            sit->second.localDest = dest;
        }
    }

    drainPendingLinks();
}

void WebRtcAgentService::cleanupLink(LinkState& link, framedag_base::FrameDestination* dest)
{
    for (auto& [src, d] : link.localLinks) {
        if (src && d) {
            src->removeAudioDestination(d);
            src->removeVideoDestination(d);
            src->removeDataDestination(d);
        }
    }
    if (dest) {
        for (auto& client : link.remoteClients) {
            client->removeAudioDestination(dest);
            client->removeVideoDestination(dest);
            client->removeDataDestination(dest);
        }
    }
    link.remoteClients.clear();
}

grpc::Status WebRtcAgentService::Cutoff(grpc::ServerContext* /*context*/,
                                        const framedag::CutoffRequest* request,
                                        framedag::SimpleReply* response)
{
    LinkState link;
    framedag_base::FrameDestination* dest = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        if (auto sit = m_mediaSubscriptions.find(request->id()); sit != m_mediaSubscriptions.end()) {
            dest = sit->second.localDest;
        }
        if (auto lit = m_links.find(request->id()); lit != m_links.end()) {
            link = std::move(lit->second);
            m_links.erase(lit);
        }
    }
    cleanupLink(link, dest);
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::SessionControl(grpc::ServerContext* /*context*/,
                                                const framedag::webrtc_agent::ControlRequest* request,
                                                framedag::SimpleReply* response)
{
    std::shared_ptr<WebRtcTransport> transport;
    {
        std::scoped_lock lock(m_mutex);
        if (auto it = m_transports.find(request->id()); it != m_transports.end()) {
            transport = it->second;
        }
    }
    if (!transport) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "transport not found");
    }
    const bool enabled = (request->action() == "on" || request->action() == "play");
    for (const auto& trackId : request->tracks()) {
        transport->setTrackEnabled(trackId, enabled);
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::GetInternalAddress(grpc::ServerContext* /*context*/,
                                                    const framedag::Empty* /*request*/,
                                                    framedag::AddressReply* response)
{
    response->set_ip(m_config.internalIp);
    response->set_port(static_cast<int32_t>(m_internalServer->getListeningPort()));
    return grpc::Status::OK;
}

grpc::Status WebRtcAgentService::ListenToNotifications(
    grpc::ServerContext* context,
    const framedag::ListenRequest* /*request*/,
    grpc::ServerWriter<framedag::ProgressNotification>* writer)
{
    auto queue = std::make_shared<NotificationQueue>();
    {
        std::scoped_lock lock(m_notifyMutex);
        if (m_shuttingDown.load(std::memory_order_acquire)) {
            return grpc::Status::OK;
        }
        m_listeners.push_back(queue);
    }

    while (!context->IsCancelled() && !m_shuttingDown.load(std::memory_order_acquire)) {
        std::unique_lock<std::mutex> lock(queue->mutex);
        queue->cv.wait_for(lock, 50ms, [&]() {
            return queue->closed || !queue->items.empty() ||
                   m_shuttingDown.load(std::memory_order_acquire);
        });
        while (!queue->items.empty()) {
            framedag::ProgressNotification notif = std::move(queue->items.front());
            queue->items.pop();
            lock.unlock();
            if (!writer->Write(notif)) {
                return grpc::Status::OK;
            }
            lock.lock();
        }
        if (queue->closed) {
            break;
        }
    }

    {
        std::scoped_lock lock(m_notifyMutex);
        std::erase(m_listeners, queue);
    }
    return grpc::Status::OK;
}

void WebRtcAgentService::onConnected(const std::string& id)
{
    ELOG_DEBUG("Internal client connected for stream %s", id.c_str());
}

void WebRtcAgentService::onDisconnected(const std::string& id)
{
    ELOG_DEBUG("Internal client disconnected for stream %s", id.c_str());
}

} // namespace framedag_webrtc

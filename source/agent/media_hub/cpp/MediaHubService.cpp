// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "MediaHubService.h"

#include <algorithm>
#include <chrono>

#include <nlohmann/json.hpp>

namespace framedag_media_hub {

DEFINE_LOGGER(MediaHubService, "framedag.MediaHubService");

using namespace std::chrono_literals;

namespace {

using json = nlohmann::json;

framedag::media_hub::Permission defaultPermission()
{
    framedag::media_hub::Permission p;
    p.mutable_publish()->set_audio(true);
    p.mutable_publish()->set_video(true);
    p.mutable_subscribe()->set_audio(true);
    p.mutable_subscribe()->set_video(true);
    return p;
}

std::string endpointToJson(const framedag::media_hub::Endpoint& p)
{
    json j = {
        {"id", p.id()},
        {"user", p.user()},
        {"role", p.role()},
    };
    if (p.has_permission()) {
        j["permission"] = {
            {"publish", {{"audio", p.permission().publish().audio()},
                         {"video", p.permission().publish().video()}}},
            {"subscribe", {{"audio", p.permission().subscribe().audio()},
                           {"video", p.permission().subscribe().video()}}},
        };
    }
    return j.dump();
}

std::string mediaStreamToJson(const framedag::media_hub::MediaStream& s)
{
    json tracks = json::array();
    for (const auto& t : s.media().tracks()) {
        json tj = {
            {"id", t.id()},
            {"type", t.type()},
            {"status", t.status()},
            {"mid", t.mid()},
        };
        if (t.has_format()) {
            tj["format"] = {{"codec", t.format().codec()}};
        }
        tracks.push_back(std::move(tj));
    }
    json j = {
        {"id", s.id()},
        {"type", s.type()},
        {"media", {{"tracks", tracks}}},
        {"info", {
            {"owner", s.info().owner()},
            {"type", s.info().type()},
            {"inViews", json::array()},
        }},
    };
    for (const auto& v : s.info().inviews()) {
        j["info"]["inViews"].push_back(v);
    }
    if (s.info().has_label()) {
        j["info"]["label"] = s.info().label();
    }
    return j.dump();
}

framedag::webrtc_agent::SignalingMessage convertSignaling(
    const framedag::media_hub::SignalingMessage& in)
{
    framedag::webrtc_agent::SignalingMessage out;
    out.set_type(in.type());
    if (in.has_sdp()) {
        out.set_sdp(in.sdp());
    }
    if (in.has_candidate()) {
        auto* c = out.mutable_candidate();
        c->set_sdpmid(in.candidate().sdpmid());
        c->set_sdpmlineindex(in.candidate().sdpmlineindex());
        c->set_candidate(in.candidate().candidate());
    }
    for (const auto& rc : in.candidates()) {
        auto* c = out.add_candidates();
        c->set_sdpmid(rc.sdpmid());
        c->set_sdpmlineindex(rc.sdpmlineindex());
        c->set_candidate(rc.candidate());
    }
    if (in.has_reason()) {
        out.set_reason(in.reason());
    }
    return out;
}

std::string signalingToJson(const framedag::webrtc_agent::SignalingMessage& sig)
{
    json j = {{"type", sig.type()}};
    if (sig.has_sdp()) {
        j["sdp"] = sig.sdp();
    }
    if (sig.has_candidate()) {
        j["candidate"] = {
            {"sdpMid", sig.candidate().sdpmid()},
            {"sdpMLineIndex", sig.candidate().sdpmlineindex()},
            {"candidate", sig.candidate().candidate()},
        };
    }
    if (sig.has_reason()) {
        j["reason"] = sig.reason();
    }
    return j.dump();
}

bool hasAudioTrack(const framedag::media_hub::MediaStream& s)
{
    for (const auto& t : s.media().tracks()) {
        if (t.type() == "audio") {
            return true;
        }
    }
    return false;
}

bool hasVideoTrack(const framedag::media_hub::MediaStream& s)
{
    for (const auto& t : s.media().tracks()) {
        if (t.type() == "video") {
            return true;
        }
    }
    return false;
}

std::string firstCodec(const framedag::media_hub::MediaStream& s, const std::string& type)
{
    for (const auto& t : s.media().tracks()) {
        if (t.type() == type && t.has_format() && !t.format().codec().empty()) {
            return t.format().codec();
        }
    }
    return type == "audio" ? "opus_48000_2" : "vp8";
}

} // namespace

MediaHubService::MediaHubService(MediaHubConfig config)
    : m_config(std::move(config))
    , m_bridge(std::make_unique<MediaAgentBridge>(m_config))
    , m_cascadeBridge(std::make_unique<CascadeBridge>(
          m_config.internalIp, m_config.tlsCertFile, m_config.tlsKeyFile, m_config.tlsCaFile))
{
    ELOG_INFO("MediaHubService created (workerId=%s)", m_config.workerId.c_str());
}

MediaHubService::~MediaHubService()
{
    shutdown();
}

bool MediaHubService::registerWithCluster(const std::string& sessionId,
                                                   std::string& errorOut)
{
    return m_bridge->registerMediaHubWorker(sessionId, errorOut);
}

void MediaHubService::shutdown()
{
    if (m_shuttingDown.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (m_cascadeBridge) {
        m_cascadeBridge->stopAll();
    }
    m_bridge->stopAllListeners();
    m_bridge->unregisterMediaHubWorker();
    {
        std::scoped_lock lock(m_notifyMutex);
        for (auto& q : m_listeners) {
            std::scoped_lock qlock(q->mutex);
            q->closed = true;
            q->cv.notify_all();
        }
        m_listeners.clear();
    }
    destroyMediaSessionState();
}

void MediaHubService::sendNotificationTo(
    const std::string& targetId,
    const framedag::media_hub::SignalingNotification& notif)
{
    std::scoped_lock lock(m_notifyMutex);
    for (auto& q : m_listeners) {
        if (q->listenerId == targetId || q->listenerId == "*") {
            std::scoped_lock qlock(q->mutex);
            if (!q->closed) {
                q->items.push(notif);
                q->cv.notify_one();
            }
        }
    }
}

void MediaHubService::broadcastNotification(
    const framedag::media_hub::SignalingNotification& notif,
    const std::string& excludeId)
{
    std::scoped_lock lock(m_notifyMutex);
    for (auto& q : m_listeners) {
        if (!excludeId.empty() && q->listenerId == excludeId) {
            continue;
        }
        std::scoped_lock qlock(q->mutex);
        if (!q->closed) {
            q->items.push(notif);
            q->cv.notify_one();
        }
    }
}

void MediaHubService::handleMediaProgress(const std::string& /*endpoint*/,
                                                 const framedag::ProgressNotification& notif)
{
    if (notif.name() == "onTransportProgress") {
        framedag::webrtc_agent::TransportProgressData data;
        if (!notif.data().UnpackTo(&data)) {
            return;
        }
        std::string endpointId;
        std::string sessionId;
        {
            std::scoped_lock lock(m_mutex);
            sessionId = m_sessionId;
            auto it = m_transportToEndpointId.find(data.transportid());
            if (it != m_transportToEndpointId.end()) {
                endpointId = it->second;
            }
        }
        framedag::media_hub::SignalingNotification sigNotif;
        sigNotif.set_id(endpointId);
        sigNotif.set_name("soac");
        sigNotif.set_from(data.transportid());
        sigNotif.set_session(sessionId);
        sigNotif.set_data(json{
            {"id", data.transportid()},
            {"signaling", json::parse(signalingToJson(data.status()))},
        }.dump());
        if (!endpointId.empty()) {
            sendNotificationTo(endpointId, sigNotif);
        } else {
            broadcastNotification(sigNotif);
        }
    } else if (notif.name() == "onAudioActiveness") {
        framedag::audio_agent::AudioActivenessData data;
        if (!notif.data().UnpackTo(&data)) {
            return;
        }
        framedag::media_hub::SignalingNotification sigNotif;
        sigNotif.set_name("media_stream");
        sigNotif.set_session(m_sessionId);
        sigNotif.set_data(json{
            {"status", "update"},
            {"id", data.target().id()},
            {"data", {{"field", "activeInput"}, {"value", data.activeaudioid()}}},
        }.dump());
        broadcastNotification(sigNotif);
    } else if (notif.name() == "onVideoLayoutChange") {
        framedag::video_agent::VideoLayoutChangeData data;
        if (!notif.data().UnpackTo(&data)) {
            return;
        }
        framedag::media_hub::SignalingNotification sigNotif;
        sigNotif.set_name("media_stream");
        sigNotif.set_session(m_sessionId);
        json regions = json::array();
        for (const auto& rm : data.regions()) {
            regions.push_back({
                {"media_stream", rm.stream()},
                {"region", {
                    {"id", rm.region().id()},
                    {"shape", rm.region().shape()},
                    {"area", {
                        {"left", rm.region().area().left()},
                        {"top", rm.region().area().top()},
                        {"width", rm.region().area().width()},
                        {"height", rm.region().area().height()},
                    }},
                }},
            });
        }
        sigNotif.set_data(json{
            {"status", "update"},
            {"label", data.label()},
            {"data", {{"field", "video.layout"}, {"value", regions}}},
        }.dump());
        broadcastNotification(sigNotif);
    }
}

void MediaHubService::ensureMediaSessionInitialized(const std::string& sessionId)
{
    std::vector<std::string> viewsToCreate;
    {
        std::scoped_lock lock(m_mutex);
        if (m_initialized) {
            return;
        }
        m_initialized = true;
        m_sessionId = sessionId;
        viewsToCreate = m_config.defaultMixViews;
    }

    for (const auto& label : viewsToCreate) {
        MixViewState view;
        view.label = label;
        view.mediaStreamId = sessionId + "-" + label;

        std::string err;
        std::string aEp, vEp;
        if (m_bridge->resolveAudioAgent(view.mediaStreamId + "-audio", aEp, err)) {
            if (m_bridge->initAudioMixer(aEp, sessionId, label, err)) {
                view.audioEndpoint = aEp;
                m_bridge->audioGetInternalAddress(aEp, view.audioInternalIp, view.audioInternalPort, err);
                m_bridge->startAudioListener(
                    aEp, m_config.workerId,
                    [this](const std::string& ep, const framedag::ProgressNotification& n) {
                        handleMediaProgress(ep, n);
                    });
            }
        }
        err.clear();
        if (m_bridge->resolveVideoAgent(view.mediaStreamId + "-video", vEp, err)) {
            if (m_bridge->initVideoMixer(vEp, sessionId, label, 640, 480, 30, err)) {
                view.videoEndpoint = vEp;
                m_bridge->videoGetInternalAddress(vEp, view.videoInternalIp, view.videoInternalPort, err);
                m_bridge->startVideoListener(
                    vEp, m_config.workerId,
                    [this](const std::string& ep, const framedag::ProgressNotification& n) {
                        handleMediaProgress(ep, n);
                    });
            }
        }

        MediaStreamEntry mixedStream;
        mixedStream.isMixed = true;
        mixedStream.viewLabel = label;
        mixedStream.proto.set_id(view.mediaStreamId);
        mixedStream.proto.set_type("mixed");
        mixedStream.proto.mutable_info()->set_label(label);
        if (!view.audioEndpoint.empty()) {
            auto* t = mixedStream.proto.mutable_media()->add_tracks();
            t->set_id(view.mediaStreamId + "-a0");
            t->set_type("audio");
            t->set_status("active");
            t->mutable_format()->set_codec("opus_48000_2");
        }
        if (!view.videoEndpoint.empty()) {
            auto* t = mixedStream.proto.mutable_media()->add_tracks();
            t->set_id(view.mediaStreamId + "-v0");
            t->set_type("video");
            t->set_status("active");
            t->mutable_format()->set_codec("vp8");
        }

        std::scoped_lock lock(m_mutex);
        m_views[label] = view;
        m_mediaStreamToView[view.mediaStreamId] = label;
        m_mediaStreams[view.mediaStreamId] = mixedStream;
    }
}

grpc::Status MediaHubService::AttachEndpoint(grpc::ServerContext* /*context*/,
                                          const framedag::media_hub::AttachEndpointRequest* request,
                                          framedag::media_hub::AttachEndpointReply* response)
{
    const auto& pIn = request->endpoint();
    if (pIn.id().empty()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "endpoint id is required");
    }

    ensureMediaSessionInitialized(request->sessionid());

    framedag::media_hub::Endpoint p = pIn;
    if (!p.has_permission()) {
        *p.mutable_permission() = defaultPermission();
    }

    {
        std::scoped_lock lock(m_mutex);
        m_endpoints[p.id()] = p;

        *response->mutable_permission() = p.permission();
        auto* session = response->mutable_session();
        session->set_id(m_sessionId);
        for (const auto& [label, view] : m_views) {
            (void)view;
            session->add_views(label);
        }
        for (const auto& [id, part] : m_endpoints) {
            (void)id;
            *session->add_endpoints() = part;
        }
        for (const auto& [id, s] : m_mediaStreams) {
            (void)id;
            *session->add_mediastreams() = s.proto;
        }
    }

    framedag::media_hub::SignalingNotification notif;
    notif.set_name("endpoint");
    notif.set_session(m_sessionId);
    notif.set_data(json{
        {"action", "join"},
        {"data", json::parse(endpointToJson(p))},
    }.dump());
    broadcastNotification(notif, p.id());

    return grpc::Status::OK;
}

void MediaHubService::cleanupMediaStream(const std::string& mediaStreamId)
{
    MediaStreamEntry entry;
    std::vector<std::string> viewLabels;
    bool found = false;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_mediaStreams.find(mediaStreamId);
        if (it == m_mediaStreams.end() || it->second.isMixed) {
            return;
        }
        entry = it->second;
        viewLabels.assign(entry.inViews.begin(), entry.inViews.end());
        m_mediaStreams.erase(it);
        found = true;
    }
    if (!found) {
        return;
    }
    for (const auto& label : viewLabels) {
        removeMediaStreamFromView(mediaStreamId, label);
    }
    if (!entry.webrtcEndpoint.empty()) {
        m_bridge->webrtcUnpublish(entry.webrtcEndpoint, mediaStreamId);
    }

    framedag::media_hub::SignalingNotification notif;
    notif.set_name("media_stream");
    notif.set_session(m_sessionId);
    notif.set_data(json{{"status", "remove"}, {"id", mediaStreamId}}.dump());
    broadcastNotification(notif);
}

void MediaHubService::cleanupMediaSubscription(const std::string& subId)
{
    MediaSubscriptionEntry entry;
    bool found = false;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_mediaSubscriptions.find(subId);
        if (it == m_mediaSubscriptions.end()) {
            return;
        }
        entry = it->second;
        m_mediaSubscriptions.erase(it);
        found = true;
    }
    if (!found) {
        return;
    }
    if (!entry.webrtcEndpoint.empty()) {
        m_bridge->webrtcCutoff(entry.webrtcEndpoint, subId);
        m_bridge->webrtcUnsubscribe(entry.webrtcEndpoint, subId);
    }
    if (!entry.audioEndpoint.empty() && !entry.audioGenId.empty()) {
        m_bridge->audioDegenerate(entry.audioEndpoint, entry.audioGenId);
    }
    if (!entry.videoEndpoint.empty() && !entry.videoGenId.empty()) {
        m_bridge->videoDegenerate(entry.videoEndpoint, entry.videoGenId);
    }
}

void MediaHubService::cleanupEndpoint(const std::string& endpointId,
                                                const std::string& action)
{
    std::vector<std::string> mediaStreamIds;
    std::vector<std::string> subIds;
    std::vector<std::pair<std::string, std::string>> transports;
    bool existed = false;
    {
        std::scoped_lock lock(m_mutex);
        existed = m_endpoints.erase(endpointId) > 0;
        for (const auto& [sid, s] : m_mediaStreams) {
            if (!s.isMixed && s.ownerId == endpointId) {
                mediaStreamIds.push_back(sid);
            }
        }
        for (const auto& [subId, sub] : m_mediaSubscriptions) {
            if (sub.endpointId == endpointId) {
                subIds.push_back(subId);
            }
        }
        for (auto it = m_transportToEndpointId.begin(); it != m_transportToEndpointId.end();) {
            if (it->second == endpointId) {
                auto epIt = m_transportToAgentEndpoint.find(it->first);
                if (epIt != m_transportToAgentEndpoint.end()) {
                    transports.emplace_back(it->first, epIt->second);
                    m_transportToAgentEndpoint.erase(epIt);
                }
                it = m_transportToEndpointId.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (const auto& subId : subIds) {
        cleanupMediaSubscription(subId);
    }
    for (const auto& sid : mediaStreamIds) {
        cleanupMediaStream(sid);
    }
    for (const auto& [tid, ep] : transports) {
        m_bridge->destroyTransport(ep, tid);
    }

    if (existed) {
        framedag::media_hub::SignalingNotification notif;
        notif.set_name("endpoint");
        notif.set_session(m_sessionId);
        notif.set_data(json{{"action", action}, {"data", endpointId}}.dump());
        broadcastNotification(notif, endpointId);
    }
}

grpc::Status MediaHubService::DetachEndpoint(grpc::ServerContext* /*context*/,
                                           const framedag::IdRequest* request,
                                           framedag::SimpleReply* response)
{
    cleanupEndpoint(request->id(), "leave");
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::Text(grpc::ServerContext* /*context*/,
                                          const framedag::media_hub::TextRequest* request,
                                          framedag::SimpleReply* response)
{
    {
        std::scoped_lock lock(m_mutex);
        if (m_endpoints.count(request->from()) == 0) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "sender endpoint not found");
        }
    }
    framedag::media_hub::SignalingNotification notif;
    notif.set_name("text");
    notif.set_from(request->from());
    notif.set_session(m_sessionId);
    notif.set_data(json{
        {"message", request->message()},
        {"from", request->from()},
        {"to", request->to()},
    }.dump());

    if (request->to().empty() || request->to() == "all") {
        broadcastNotification(notif, request->from());
    } else {
        notif.set_id(request->to());
        sendNotificationTo(request->to(), notif);
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::Publish(grpc::ServerContext* /*context*/,
                                             const framedag::media_hub::MediaSessionPublish* request,
                                             framedag::SimpleReply* response)
{
    const std::string& pid = request->endpointid();
    const std::string& mediaStreamId = request->mediastreamid();
    framedag::media_hub::Endpoint endpoint;
    {
        std::scoped_lock lock(m_mutex);
        auto pit = m_endpoints.find(pid);
        if (pit == m_endpoints.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "endpoint not found");
        }
        endpoint = pit->second;
    }

    const auto& pubInfo = request->pubinfo();
    const std::string transportId =
        pubInfo.has_transportid() && !pubInfo.transportid().empty()
            ? pubInfo.transportid()
            : (pubInfo.has_transport() && !pubInfo.transport().id().empty()
                   ? pubInfo.transport().id()
                   : ("tr-" + mediaStreamId));

    std::vector<WebRtcTrackSpec> tracks;
    if (pubInfo.has_media()) {
        const auto& m = pubInfo.media();
        if (m.tracks_size() > 0) {
            for (const auto& t : m.tracks()) {
                WebRtcTrackSpec spec;
                spec.mid = t.has_mid() && !t.mid().empty() ? t.mid() : std::to_string(tracks.size());
                spec.type = t.type();
                tracks.push_back(std::move(spec));
            }
        } else {
            if (m.has_audio()) {
                tracks.push_back(WebRtcTrackSpec{"0", "audio", ""});
            }
            if (m.has_video()) {
                tracks.push_back(WebRtcTrackSpec{m.has_audio() ? "1" : "0", "video", ""});
            }
        }
    }

    if (endpoint.has_permission()) {
        for (const auto& t : tracks) {
            if (t.type == "audio" && !endpoint.permission().publish().audio()) {
                return grpc::Status(grpc::StatusCode::PERMISSION_DENIED, "audio publish denied");
            }
            if (t.type == "video" && !endpoint.permission().publish().video()) {
                return grpc::Status(grpc::StatusCode::PERMISSION_DENIED, "video publish denied");
            }
        }
    }

    std::string webrtcEndpoint;
    std::string internalIp;
    int32_t internalPort = 0;
    std::string err;
    if (m_bridge->resolveWebRtcAgent(mediaStreamId, webrtcEndpoint, err)) {
        bool needCreate = false;
        {
            std::scoped_lock lock(m_mutex);
            needCreate = (!m_transportToAgentEndpoint.contains(transportId));
        }
        if (needCreate) {
            if (!m_bridge->createTransport(webrtcEndpoint, transportId, m_config.workerId, err)) {
                ELOG_WARN("CreateTransport failed on %s: %s", webrtcEndpoint.c_str(), err.c_str());
            } else {
                std::scoped_lock lock(m_mutex);
                m_transportToAgentEndpoint[transportId] = webrtcEndpoint;
                m_transportToEndpointId[transportId] = pid;
            }
        }
        m_bridge->startWebRtcListener(
            webrtcEndpoint, m_config.workerId,
            [this](const std::string& ep, const framedag::ProgressNotification& n) {
                handleMediaProgress(ep, n);
            });
        if (!m_bridge->webrtcPublish(webrtcEndpoint, mediaStreamId, transportId, tracks, pid, err)) {
            ELOG_WARN("WebRtcAgent Publish failed on %s: %s", webrtcEndpoint.c_str(), err.c_str());
        }
        m_bridge->webrtcGetInternalAddress(webrtcEndpoint, internalIp, internalPort, err);
    }

    MediaStreamEntry entry;
    entry.ownerId = pid;
    entry.transportId = transportId;
    entry.webrtcEndpoint = webrtcEndpoint;
    entry.internalIp = internalIp;
    entry.internalPort = internalPort;
    entry.isMixed = false;
    entry.proto.set_id(mediaStreamId);
    entry.proto.set_type("forward");
    entry.proto.mutable_info()->set_owner(pid);
    entry.proto.mutable_info()->set_type(pubInfo.type());
    if (pubInfo.has_media()) {
        const auto& m = pubInfo.media();
        if (m.tracks_size() > 0) {
            for (const auto& t : m.tracks()) {
                auto* nt = entry.proto.mutable_media()->add_tracks();
                *nt = t;
                if (nt->status().empty()) {
                    nt->set_status("active");
                }
            }
        } else {
            if (m.has_audio()) {
                auto* t = entry.proto.mutable_media()->add_tracks();
                t->set_id(mediaStreamId + "-a0");
                t->set_type("audio");
                t->set_mid("0");
                t->set_status("active");
                t->mutable_format()->set_codec(m.audio().codec().empty() ? "opus_48000_2" : m.audio().codec());
            }
            if (m.has_video()) {
                auto* t = entry.proto.mutable_media()->add_tracks();
                t->set_id(mediaStreamId + "-v0");
                t->set_type("video");
                t->set_mid(m.has_audio() ? "1" : "0");
                t->set_status("active");
                t->mutable_format()->set_codec(m.video().codec().empty() ? "vp8" : m.video().codec());
            }
        }
    }

    {
        std::scoped_lock lock(m_mutex);
        m_mediaStreams[mediaStreamId] = entry;
    }

    framedag::media_hub::SignalingNotification notif;
    notif.set_name("media_stream");
    notif.set_session(m_sessionId);
    notif.set_data(json{
        {"status", "add"},
        {"id", mediaStreamId},
        {"data", json::parse(mediaStreamToJson(entry.proto))},
    }.dump());
    broadcastNotification(notif);

    response->set_message(mediaStreamId);
    return grpc::Status::OK;
}

grpc::Status MediaHubService::Unpublish(grpc::ServerContext* /*context*/,
                                               const framedag::media_hub::EndRequest* request,
                                               framedag::SimpleReply* response)
{
    cleanupMediaStream(request->targetid());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::Subscribe(grpc::ServerContext* /*context*/,
                                               const framedag::media_hub::MediaSessionSubscribe* request,
                                               framedag::SimpleReply* response)
{
    const std::string& pid = request->endpointid();
    const std::string& subId = request->mediasubscriptionid();
    const auto& subInfo = request->subinfo();

    framedag::media_hub::Endpoint endpoint;
    {
        std::scoped_lock lock(m_mutex);
        auto pit = m_endpoints.find(pid);
        if (pit == m_endpoints.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "endpoint not found");
        }
        endpoint = pit->second;
    }

    std::string audioFrom;
    std::string videoFrom;
    if (subInfo.has_media()) {
        if (subInfo.media().has_audio() && !subInfo.media().audio().from().empty()) {
            audioFrom = subInfo.media().audio().from();
        }
        if (subInfo.media().has_video() && !subInfo.media().video().from().empty()) {
            videoFrom = subInfo.media().video().from();
        }
        for (const auto& t : subInfo.media().tracks()) {
            if (t.type() == "audio" && t.has_from() && audioFrom.empty()) {
                audioFrom = t.from();
            } else if (t.type() == "video" && t.has_from() && videoFrom.empty()) {
                videoFrom = t.from();
            }
        }
    }

    if (endpoint.has_permission()) {
        if (!audioFrom.empty() && !endpoint.permission().subscribe().audio()) {
            return grpc::Status(grpc::StatusCode::PERMISSION_DENIED, "audio subscribe denied");
        }
        if (!videoFrom.empty() && !endpoint.permission().subscribe().video()) {
            return grpc::Status(grpc::StatusCode::PERMISSION_DENIED, "video subscribe denied");
        }
    }

    MediaStreamEntry audioSrcStream, videoSrcStream;
    bool hasAudioSrc = false, hasVideoSrc = false;
    {
        std::scoped_lock lock(m_mutex);
        if (!audioFrom.empty()) {
            auto it = m_mediaStreams.find(audioFrom);
            if (it == m_mediaStreams.end()) {
                return grpc::Status(grpc::StatusCode::NOT_FOUND, "audio source stream not found");
            }
            audioSrcStream = it->second;
            hasAudioSrc = true;
        }
        if (!videoFrom.empty()) {
            auto it = m_mediaStreams.find(videoFrom);
            if (it == m_mediaStreams.end()) {
                return grpc::Status(grpc::StatusCode::NOT_FOUND, "video source stream not found");
            }
            videoSrcStream = it->second;
            hasVideoSrc = true;
        }
    }

    const std::string transportId =
        subInfo.has_transportid() && !subInfo.transportid().empty()
            ? subInfo.transportid()
            : (subInfo.has_transport() && !subInfo.transport().id().empty()
                   ? subInfo.transport().id()
                   : ("tr-" + subId));

    MediaSubscriptionEntry sub;
    sub.endpointId = pid;
    sub.transportId = transportId;
    sub.audioFrom = audioFrom;
    sub.videoFrom = videoFrom;
    sub.proto.set_id(subId);

    InternalTrackEndpoint aLink, vLink;
    std::string err;

    if (hasAudioSrc) {
        auto* sa = sub.proto.mutable_media()->mutable_audio();
        sa->set_from(audioFrom);
        sa->set_status("active");
        sa->mutable_format()->set_codec("opus_48000_2");
        if (audioSrcStream.isMixed) {
            MixViewState view;
            {
                std::scoped_lock lock(m_mutex);
                view = m_views[audioSrcStream.viewLabel];
            }
            if (!view.audioEndpoint.empty()) {
                std::string genId;
                if (m_bridge->audioGenerate(view.audioEndpoint, pid, "opus_48000_2", genId, err)) {
                    sub.audioEndpoint = view.audioEndpoint;
                    sub.audioGenId = genId;
                    aLink = {genId, view.audioInternalIp, view.audioInternalPort};
                }
            }
        } else {
            aLink = {audioFrom, audioSrcStream.internalIp, audioSrcStream.internalPort};
        }
    }

    if (hasVideoSrc) {
        auto* sv = sub.proto.mutable_media()->mutable_video();
        sv->set_from(videoFrom);
        sv->set_status("active");
        sv->mutable_format()->set_codec("vp8");
        if (videoSrcStream.isMixed) {
            MixViewState view;
            {
                std::scoped_lock lock(m_mutex);
                view = m_views[videoSrcStream.viewLabel];
            }
            if (!view.videoEndpoint.empty()) {
                std::string genId;
                if (m_bridge->videoGenerate(view.videoEndpoint, "vp8", 640, 480, 30, genId, err)) {
                    sub.videoEndpoint = view.videoEndpoint;
                    sub.videoGenId = genId;
                    vLink = {genId, view.videoInternalIp, view.videoInternalPort};
                }
            }
        } else {
            vLink = {videoFrom, videoSrcStream.internalIp, videoSrcStream.internalPort};
        }
    }

    std::string webrtcEndpoint;
    if (m_bridge->resolveWebRtcAgent(subId, webrtcEndpoint, err)) {
        sub.webrtcEndpoint = webrtcEndpoint;
        bool needCreate = false;
        {
            std::scoped_lock lock(m_mutex);
            needCreate = (!m_transportToAgentEndpoint.contains(transportId));
        }
        if (needCreate) {
            if (m_bridge->createTransport(webrtcEndpoint, transportId, m_config.workerId, err)) {
                std::scoped_lock lock(m_mutex);
                m_transportToAgentEndpoint[transportId] = webrtcEndpoint;
                m_transportToEndpointId[transportId] = pid;
            }
        }
        m_bridge->startWebRtcListener(
            webrtcEndpoint, m_config.workerId,
            [this](const std::string& ep, const framedag::ProgressNotification& n) {
                handleMediaProgress(ep, n);
            });
        std::vector<WebRtcTrackSpec> tracks;
        if (hasAudioSrc) {
            tracks.push_back(WebRtcTrackSpec{"0", "audio", audioFrom});
        }
        if (hasVideoSrc) {
            tracks.push_back(WebRtcTrackSpec{hasAudioSrc ? "1" : "0", "video", videoFrom});
        }
        m_bridge->webrtcSubscribe(webrtcEndpoint, subId, transportId, tracks, err);
        if (!aLink.id.empty() || !vLink.id.empty()) {
            m_bridge->webrtcLinkup(
                webrtcEndpoint,
                subId,
                aLink.id.empty() ? nullptr : &aLink,
                vLink.id.empty() ? nullptr : &vLink,
                err);
        }
    }

    {
        std::scoped_lock lock(m_mutex);
        m_mediaSubscriptions[subId] = sub;
    }

    response->set_message(subId);
    return grpc::Status::OK;
}

grpc::Status MediaHubService::Unsubscribe(grpc::ServerContext* /*context*/,
                                                 const framedag::media_hub::EndRequest* request,
                                                 framedag::SimpleReply* response)
{
    cleanupMediaSubscription(request->targetid());
    response->set_message("ok");
    return grpc::Status::OK;
}

void MediaHubService::applyMediaStreamCommand(MediaStreamEntry& stream,
                                                const std::string& commandJson)
{
    auto cmd = json::parse(commandJson, nullptr, false);
    if (cmd.is_discarded()) {
        return;
    }
    auto applyOne = [&](const json& op) {
        const std::string path = op.value("path", "");
        const std::string operation = op.value("op", "");
        if (path == "/media/audio/status" && op.contains("value")) {
            for (auto& t : *stream.proto.mutable_media()->mutable_tracks()) {
                if (t.type() == "audio") {
                    t.set_status(op["value"].get<std::string>());
                }
            }
        } else if (path == "/media/video/status" && op.contains("value")) {
            for (auto& t : *stream.proto.mutable_media()->mutable_tracks()) {
                if (t.type() == "video") {
                    t.set_status(op["value"].get<std::string>());
                }
            }
        } else if (path == "/info/inViews" && op.contains("value") && op["value"].is_string()) {
            const std::string view = op["value"].get<std::string>();
            if (operation == "add") {
                stream.inViews.insert(view);
            } else if (operation == "remove") {
                stream.inViews.erase(view);
            }
            stream.proto.mutable_info()->clear_inviews();
            for (const auto& v : stream.inViews) {
                stream.proto.mutable_info()->add_inviews(v);
            }
        }
    };
    if (cmd.is_array()) {
        for (const auto& item : cmd) {
            if (item.is_object()) {
                applyOne(item);
            }
        }
    } else if (cmd.is_object()) {
        if (cmd.contains("operation") && cmd.contains("data")) {
            const std::string op = cmd.value("operation", "");
            const std::string data = cmd.value("data", "");
            for (auto& t : *stream.proto.mutable_media()->mutable_tracks()) {
                if (data == "av" || data == t.type()) {
                    t.set_status(op == "pause" ? "inactive" : "active");
                }
            }
        } else {
            applyOne(cmd);
        }
    }
}

void MediaHubService::applyMediaSubscriptionCommand(MediaSubscriptionEntry& sub,
                                                      const std::string& commandJson)
{
    auto cmd = json::parse(commandJson, nullptr, false);
    if (cmd.is_discarded()) {
        return;
    }
    auto applyOne = [&](const json& op) {
        const std::string path = op.value("path", "");
        if (path == "/media/audio/status" && op.contains("value") && sub.proto.media().has_audio()) {
            sub.proto.mutable_media()->mutable_audio()->set_status(op["value"].get<std::string>());
        } else if (path == "/media/video/status" && op.contains("value") && sub.proto.media().has_video()) {
            sub.proto.mutable_media()->mutable_video()->set_status(op["value"].get<std::string>());
        }
    };
    if (cmd.is_array()) {
        for (const auto& item : cmd) {
            if (item.is_object()) {
                applyOne(item);
            }
        }
    } else if (cmd.is_object()) {
        applyOne(cmd);
    }
}

void MediaHubService::addMediaStreamToView(const std::string& mediaStreamId,
                                             const std::string& viewLabel)
{
    MediaStreamEntry stream;
    MixViewState view;
    {
        std::scoped_lock lock(m_mutex);
        auto sit = m_mediaStreams.find(mediaStreamId);
        auto vit = m_views.find(viewLabel);
        if (sit == m_mediaStreams.end() || vit == m_views.end()) {
            return;
        }
        stream = sit->second;
        view = vit->second;
        if (vit->second.inputStreams.contains(mediaStreamId)) {
            return;
        }
        vit->second.inputStreams.insert(mediaStreamId);
        sit->second.inViews.insert(viewLabel);
        sit->second.proto.mutable_info()->clear_inviews();
        for (const auto& v : sit->second.inViews) {
            sit->second.proto.mutable_info()->add_inviews(v);
        }
    }

    std::string err;
    if (!view.audioEndpoint.empty() && hasAudioTrack(stream.proto)) {
        const std::string codec = firstCodec(stream.proto, "audio");
        if (m_bridge->audioAddInput(view.audioEndpoint, mediaStreamId, stream.ownerId, codec, err) &&
            !stream.internalIp.empty() && stream.internalPort > 0) {
            m_bridge->audioLinkup(
                view.audioEndpoint, mediaStreamId,
                InternalTrackEndpoint{mediaStreamId, stream.internalIp, stream.internalPort}, err);
        }
    }
    if (!view.videoEndpoint.empty() && hasVideoTrack(stream.proto)) {
        const std::string codec = firstCodec(stream.proto, "video");
        if (m_bridge->videoAddInput(view.videoEndpoint, mediaStreamId, codec, err) &&
            !stream.internalIp.empty() && stream.internalPort > 0) {
            m_bridge->videoLinkup(
                view.videoEndpoint, mediaStreamId,
                InternalTrackEndpoint{mediaStreamId, stream.internalIp, stream.internalPort}, err);
        }
    }
}

void MediaHubService::removeMediaStreamFromView(const std::string& mediaStreamId,
                                                  const std::string& viewLabel)
{
    MixViewState view;
    {
        std::scoped_lock lock(m_mutex);
        auto vit = m_views.find(viewLabel);
        if (vit == m_views.end()) {
            return;
        }
        vit->second.inputStreams.erase(mediaStreamId);
        view = vit->second;
        auto sit = m_mediaStreams.find(mediaStreamId);
        if (sit != m_mediaStreams.end()) {
            sit->second.inViews.erase(viewLabel);
            sit->second.proto.mutable_info()->clear_inviews();
            for (const auto& v : sit->second.inViews) {
                sit->second.proto.mutable_info()->add_inviews(v);
            }
        }
    }
    if (!view.audioEndpoint.empty()) {
        m_bridge->audioCutoff(view.audioEndpoint, mediaStreamId);
        m_bridge->audioRemoveInput(view.audioEndpoint, mediaStreamId);
    }
    if (!view.videoEndpoint.empty()) {
        m_bridge->videoCutoff(view.videoEndpoint, mediaStreamId);
        m_bridge->videoRemoveInput(view.videoEndpoint, mediaStreamId);
    }
}

grpc::Status MediaHubService::MediaStreamControl(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::ControlRequest* request,
    framedag::SimpleReply* response)
{
    std::string webrtcEndpoint;
    framedag::media_hub::MediaStream updated;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_mediaStreams.find(request->targetid());
        if (it == m_mediaStreams.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "stream not found");
        }
        applyMediaStreamCommand(it->second, request->command());
        webrtcEndpoint = it->second.webrtcEndpoint;
        updated = it->second.proto;
    }
    if (!webrtcEndpoint.empty()) {
        std::string err;
        m_bridge->webrtcSessionControl(webrtcEndpoint, request->targetid(), "in",
                                       request->command(), {}, err);
    }
    framedag::media_hub::SignalingNotification notif;
    notif.set_name("media_stream");
    notif.set_session(m_sessionId);
    notif.set_data(json{
        {"status", "update"},
        {"id", request->targetid()},
        {"data", json::parse(mediaStreamToJson(updated))},
    }.dump());
    broadcastNotification(notif);

    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::MediaSubscriptionControl(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::ControlRequest* request,
    framedag::SimpleReply* response)
{
    std::string webrtcEndpoint;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_mediaSubscriptions.find(request->targetid());
        if (it == m_mediaSubscriptions.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "mediaSubscription not found");
        }
        applyMediaSubscriptionCommand(it->second, request->command());
        webrtcEndpoint = it->second.webrtcEndpoint;
    }
    if (!webrtcEndpoint.empty()) {
        std::string err;
        m_bridge->webrtcSessionControl(webrtcEndpoint, request->targetid(), "out",
                                       request->command(), {}, err);
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

void MediaHubService::destroyMediaSessionState()
{
    std::vector<std::string> subIds, mediaStreamIds;
    std::vector<MixViewState> views;
    std::vector<std::pair<std::string, std::string>> transports;
    {
        std::scoped_lock lock(m_mutex);
        for (const auto& [id, s] : m_mediaSubscriptions) {
            (void)s;
            subIds.push_back(id);
        }
        for (const auto& [id, s] : m_mediaStreams) {
            if (!s.isMixed) {
                mediaStreamIds.push_back(id);
            }
        }
        for (const auto& [label, v] : m_views) {
            (void)label;
            views.push_back(v);
        }
        for (const auto& [tid, ep] : m_transportToAgentEndpoint) {
            transports.emplace_back(tid, ep);
        }
        m_endpoints.clear();
        m_transportToAgentEndpoint.clear();
        m_transportToEndpointId.clear();
        m_mediaStreamToView.clear();
    }

    for (const auto& id : subIds) {
        cleanupMediaSubscription(id);
    }
    for (const auto& id : mediaStreamIds) {
        cleanupMediaStream(id);
    }
    for (const auto& [tid, ep] : transports) {
        m_bridge->destroyTransport(ep, tid);
    }
    for (const auto& v : views) {
        if (!v.audioEndpoint.empty()) {
            m_bridge->deinitAudioMixer(v.audioEndpoint);
        }
        if (!v.videoEndpoint.empty()) {
            m_bridge->deinitVideoMixer(v.videoEndpoint);
        }
    }

    std::scoped_lock lock(m_mutex);
    m_views.clear();
    m_mediaStreams.clear();
    m_mediaSubscriptions.clear();
    m_initialized = false;
}

grpc::Status MediaHubService::DestroyMediaSession(grpc::ServerContext* /*context*/,
                                             const framedag::Empty* /*request*/,
                                             framedag::SimpleReply* response)
{
    destroyMediaSessionState();
    response->set_message("ok");
    return grpc::Status::OK;
}

// ---------- OAM RPCs ----------

grpc::Status MediaHubService::GetEndpoints(
    grpc::ServerContext* /*context*/,
    const framedag::Empty* /*request*/,
    framedag::media_hub::EndpointsReply* response)
{
    std::scoped_lock lock(m_mutex);
    for (const auto& [id, p] : m_endpoints) {
        (void)id;
        *response->add_result() = p;
    }
    return grpc::Status::OK;
}

grpc::Status MediaHubService::ControlEndpoint(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::UpdateEndpointRequest* request,
    framedag::media_hub::Endpoint* response)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_endpoints.find(request->endpointid());
    if (it == m_endpoints.end()) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "endpoint not found");
    }
    auto ops = json::parse(request->jsonpatch(), nullptr, false);
    if (!ops.is_discarded() && ops.is_array()) {
        auto* perm = it->second.mutable_permission();
        for (const auto& op : ops) {
            if (!op.is_object() || !op.contains("path") || !op.contains("value")) {
                continue;
            }
            const std::string path = op.value("path", "");
            if (!op["value"].is_boolean()) {
                continue;
            }
            const bool val = op["value"].get<bool>();
            if (path == "/permission/publish/audio") {
                perm->mutable_publish()->set_audio(val);
            } else if (path == "/permission/publish/video") {
                perm->mutable_publish()->set_video(val);
            } else if (path == "/permission/subscribe/audio") {
                perm->mutable_subscribe()->set_audio(val);
            } else if (path == "/permission/subscribe/video") {
                perm->mutable_subscribe()->set_video(val);
            }
        }
    }
    *response = it->second;
    return grpc::Status::OK;
}

grpc::Status MediaHubService::DropEndpoint(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::media_hub::Endpoint* response)
{
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_endpoints.find(request->id());
        if (it == m_endpoints.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "endpoint not found");
        }
        *response = it->second;
    }
    cleanupEndpoint(request->id(), "drop");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::GetMediaStreams(
    grpc::ServerContext* /*context*/,
    const framedag::Empty* /*request*/,
    framedag::media_hub::MediaStreamsReply* response)
{
    std::scoped_lock lock(m_mutex);
    for (const auto& [id, s] : m_mediaStreams) {
        (void)id;
        *response->add_result() = s.proto;
    }
    return grpc::Status::OK;
}

grpc::Status MediaHubService::GetMediaStreamInfo(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::media_hub::MediaStream* response)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_mediaStreams.find(request->id());
    if (it == m_mediaStreams.end()) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "stream not found");
    }
    *response = it->second.proto;
    return grpc::Status::OK;
}

grpc::Status MediaHubService::ControlMediaStream(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::ManageControlRequest* request,
    framedag::media_hub::MediaStream* response)
{
    std::vector<std::pair<std::string, std::string>> viewAdds;
    std::vector<std::pair<std::string, std::string>> viewRemoves;

    {
        std::scoped_lock lock(m_mutex);
        auto it = m_mediaStreams.find(request->id());
        if (it == m_mediaStreams.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "stream not found");
        }
        for (const auto& cmdStr : request->commands()) {
            auto j = json::parse(cmdStr, nullptr, false);
            if (!j.is_discarded() && j.is_object() && j.value("path", "") == "/info/inViews" &&
                j.contains("value") && j["value"].is_string()) {
                const std::string op = j.value("op", "");
                const std::string label = j["value"].get<std::string>();
                if (op == "add") {
                    viewAdds.emplace_back(request->id(), label);
                } else if (op == "remove") {
                    viewRemoves.emplace_back(request->id(), label);
                }
            } else {
                applyMediaStreamCommand(it->second, cmdStr);
            }
        }
    }

    for (const auto& [sid, label] : viewAdds) {
        addMediaStreamToView(sid, label);
    }
    for (const auto& [sid, label] : viewRemoves) {
        removeMediaStreamFromView(sid, label);
    }

    std::scoped_lock lock(m_mutex);
    auto it = m_mediaStreams.find(request->id());
    if (it == m_mediaStreams.end()) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "stream not found");
    }
    *response = it->second.proto;
    return grpc::Status::OK;
}

grpc::Status MediaHubService::DeleteMediaStream(grpc::ServerContext* /*context*/,
                                                  const framedag::IdRequest* request,
                                                  framedag::SimpleReply* response)
{
    cleanupMediaStream(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::GetMediaSubscriptions(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::TypeRequest* request,
    framedag::media_hub::MediaSubscriptionsReply* response)
{
    const std::string filterType = request ? request->type() : "";
    std::scoped_lock lock(m_mutex);
    for (const auto& [id, sub] : m_mediaSubscriptions) {
        (void)id;
        if (!filterType.empty() && sub.serverSubType != filterType) continue;
        *response->add_result() = sub.proto;
    }
    return grpc::Status::OK;
}

grpc::Status MediaHubService::GetMediaSubscriptionInfo(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::media_hub::MediaSubscription* response)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_mediaSubscriptions.find(request->id());
    if (it == m_mediaSubscriptions.end()) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "mediaSubscription not found");
    }
    *response = it->second.proto;
    return grpc::Status::OK;
}

grpc::Status MediaHubService::ControlMediaSubscription(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::ManageControlRequest* request,
    framedag::media_hub::MediaSubscription* response)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_mediaSubscriptions.find(request->id());
    if (it == m_mediaSubscriptions.end()) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "mediaSubscription not found");
    }
    for (const auto& cmdStr : request->commands()) {
        applyMediaSubscriptionCommand(it->second, cmdStr);
    }
    *response = it->second.proto;
    return grpc::Status::OK;
}

grpc::Status MediaHubService::DeleteMediaSubscription(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::TypeRequest* request,
    framedag::SimpleReply* /*response*/)
{
    if (request->has_id()) {
        std::string serverType;
        std::string serverEp;
        {
            std::scoped_lock lock(m_mutex);
            auto it = m_mediaSubscriptions.find(request->id());
            if (it != m_mediaSubscriptions.end() && !it->second.serverSubType.empty()) {
                serverType = it->second.serverSubType;
                serverEp = it->second.serverSubEndpoint;
                m_mediaSubscriptions.erase(it);
            }
        }
        if (!serverType.empty()) {
            std::string err;
            if (serverType == "recording") {
                m_bridge->stopRecording(serverEp, request->id(), err);
            } else if (serverType == "streaming") {
                m_bridge->stopStreamingOut(serverEp, request->id(), err);
            } else if (serverType == "analytics") {
                m_bridge->stopAnalysis(serverEp, request->id(), err);
            } else if (serverType == "platform") {
                m_bridge->stopPlatformMediaSession(serverEp, request->id(), err);
            }
        } else {
            cleanupMediaSubscription(request->id());
        }
    }
    return grpc::Status::OK;
}

// ---------- Signaling & Notifications ----------

grpc::Status MediaHubService::OnSessionSignaling(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::SignalingRequest* request,
    framedag::SimpleReply* response)
{
    std::string endpoint;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_transportToAgentEndpoint.find(request->id());
        if (it == m_transportToAgentEndpoint.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "transport not found");
        }
        endpoint = it->second;
    }
    std::string err;
    if (!m_bridge->processSignaling(endpoint, request->id(),
                                    convertSignaling(request->signaling()), err)) {
        return grpc::Status(grpc::StatusCode::INTERNAL, err);
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::ListenToNotifications(
    grpc::ServerContext* context,
    const framedag::IdRequest* request,
    grpc::ServerWriter<framedag::media_hub::SignalingNotification>* writer)
{
    auto q = std::make_shared<NotificationQueue>();
    q->listenerId = request->id().empty() ? "*" : request->id();
    {
        std::scoped_lock lock(m_notifyMutex);
        if (m_shuttingDown.load(std::memory_order_acquire)) {
            return grpc::Status::OK;
        }
        m_listeners.push_back(q);
    }

    while (!context->IsCancelled()) {
        framedag::media_hub::SignalingNotification notif;
        bool hasItem = false;
        {
            std::unique_lock<std::mutex> qlock(q->mutex);
            q->cv.wait_for(qlock, 50ms, [&] {
                return q->closed || !q->items.empty() || context->IsCancelled();
            });
            if (q->closed && q->items.empty()) {
                break;
            }
            if (!q->items.empty()) {
                notif = std::move(q->items.front());
                q->items.pop();
                hasItem = true;
            }
        }
        if (hasItem && !writer->Write(notif)) {
            break;
        }
    }

    {
        std::scoped_lock lock(m_notifyMutex);
        std::erase(m_listeners, q);
    }
    return grpc::Status::OK;
}

// ---------- Extension & Cascading RPCs ----------

bool MediaHubService::resolveMediaStreamInternalSourceLocked(const std::string& mediaStreamId,
                                                               bool isVideo,
                                                               std::string& idOut,
                                                               std::string& ipOut,
                                                               int32_t& portOut) const
{
    auto it = m_mediaStreams.find(mediaStreamId);
    if (it == m_mediaStreams.end()) {
        return false;
    }
    const auto& s = it->second;
    if (s.isMixed) {
        auto vit = m_views.find(s.viewLabel);
        if (vit == m_views.end()) {
            return false;
        }
        const auto& v = vit->second;
        idOut = mediaStreamId;
        if (isVideo) {
            ipOut = v.videoInternalIp;
            portOut = v.videoInternalPort;
        } else {
            ipOut = v.audioInternalIp;
            portOut = v.audioInternalPort;
        }
        return !ipOut.empty() && portOut > 0;
    }
    idOut = mediaStreamId;
    ipOut = s.internalIp;
    portOut = s.internalPort;
    return !ipOut.empty() && portOut > 0;
}

void MediaHubService::registerExternalMediaStreamForCascade(const std::string& mediaStreamId,
                                                              const std::string& internalIp,
                                                              int32_t internalPort,
                                                              bool hasAudio,
                                                              bool hasVideo)
{
    MediaStreamEntry entry;
    entry.proto.set_id(mediaStreamId);
    entry.proto.set_type("forward");
    entry.internalIp = internalIp;
    entry.internalPort = internalPort;
    if (hasAudio) {
        auto* t = entry.proto.mutable_media()->add_tracks();
        t->set_id(mediaStreamId + "-a0");
        t->set_type("audio");
        t->set_status("active");
        t->mutable_format()->set_codec("opus_48000_2");
    }
    if (hasVideo) {
        auto* t = entry.proto.mutable_media()->add_tracks();
        t->set_id(mediaStreamId + "-v0");
        t->set_type("video");
        t->set_status("active");
        t->mutable_format()->set_codec("vp8");
    }
    std::scoped_lock lock(m_mutex);
    m_mediaStreams[mediaStreamId] = std::move(entry);
}

grpc::Status MediaHubService::AddMediaStreamingIn(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::MediaStreamingInRequest* request,
    framedag::media_hub::MediaStream* response)
{
    ensureMediaSessionInitialized(request->sessionid());
    std::string endpoint, err;
    if (!m_bridge->resolveStreamingAgent(request->sessionid(), endpoint, err)) {
        return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
    }

    const std::string mediaStreamId = "sin_" + std::to_string(m_extIdCounter.fetch_add(1));
    framedag::streaming_agent::StreamingInAgentRequest sreq;
    sreq.set_id(mediaStreamId);
    sreq.set_url(request->pubinfo().connection().url());
    if (request->pubinfo().connection().has_transportprotocol()) {
        sreq.set_transportprotocol(request->pubinfo().connection().transportprotocol());
    }
    sreq.set_enableaudio(request->pubinfo().media().has_audio());
    sreq.set_enablevideo(request->pubinfo().media().has_video());
    if (!sreq.enableaudio() && !sreq.enablevideo()) {
        sreq.set_enableaudio(true);
        sreq.set_enablevideo(true);
    }

    framedag::streaming_agent::StreamingSessionInfo srep;
    if (!m_bridge->startStreamingIn(endpoint, sreq, srep, err)) {
        return grpc::Status(grpc::StatusCode::INTERNAL, err);
    }

    MediaStreamEntry entry;
    entry.proto.set_id(mediaStreamId);
    entry.proto.set_type("forward");
    entry.proto.mutable_info()->set_type("streaming");
    entry.internalIp = srep.internalip();
    entry.internalPort = srep.internalport();
    entry.streamingEndpoint = endpoint;
    entry.streamingInId = srep.id();
    if (srep.hasaudio()) {
        auto* t = entry.proto.mutable_media()->add_tracks();
        t->set_id(mediaStreamId + "-a0");
        t->set_type("audio");
        t->set_status("active");
        t->mutable_format()->set_codec(srep.audiocodec().empty() ? "opus_48000_2" : srep.audiocodec());
    }
    if (srep.hasvideo()) {
        auto* t = entry.proto.mutable_media()->add_tracks();
        t->set_id(mediaStreamId + "-v0");
        t->set_type("video");
        t->set_status("active");
        t->mutable_format()->set_codec(srep.videocodec().empty() ? "h264" : srep.videocodec());
    }

    std::string sessionId;
    {
        std::scoped_lock lock(m_mutex);
        sessionId = m_sessionId;
        m_mediaStreams[mediaStreamId] = entry;
    }
    framedag::media_hub::SignalingNotification notif;
    notif.set_name("media_stream");
    notif.set_session(sessionId);
    notif.set_data(json{
        {"status", "add"},
        {"id", mediaStreamId},
        {"data", json::parse(mediaStreamToJson(entry.proto))},
    }.dump());
    broadcastNotification(notif);

    *response = entry.proto;
    return grpc::Status::OK;
}

grpc::Status MediaHubService::AddServerSideMediaSubscription(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::ServerMediaSubscriptionRequest* request,
    framedag::media_hub::MediaSubscription* response)
{
    ensureMediaSessionInitialized(request->sessionid());
    const auto& info = request->subinfo();
    const std::string subType = info.type();
    const std::string subId = subType + "_" + std::to_string(m_extIdCounter.fetch_add(1));

    const bool wantAudio = info.has_media() && info.media().has_audio() &&
                           !info.media().audio().from().empty();
    const bool wantVideo = info.has_media() && info.media().has_video() &&
                           !info.media().video().from().empty();
    if (!wantAudio && !wantVideo) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "At least one of media.audio.from or media.video.from is required");
    }

    std::string aId, aIp, vId, vIp;
    int32_t aPort = 0, vPort = 0;
    {
        std::scoped_lock lock(m_mutex);
        if (wantAudio &&
            !resolveMediaStreamInternalSourceLocked(info.media().audio().from(), false, aId, aIp, aPort)) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Audio source stream not available");
        }
        if (wantVideo &&
            !resolveMediaStreamInternalSourceLocked(info.media().video().from(), true, vId, vIp, vPort)) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Video source stream not available");
        }
    }

    std::string endpoint, err;
    MediaSubscriptionEntry entry;
    entry.proto.set_id(subId);
    entry.serverSubType = subType;
    if (wantAudio) {
        entry.proto.mutable_media()->mutable_audio()->set_from(info.media().audio().from());
        entry.proto.mutable_media()->mutable_audio()->set_status("active");
    }
    if (wantVideo) {
        entry.proto.mutable_media()->mutable_video()->set_from(info.media().video().from());
        entry.proto.mutable_media()->mutable_video()->set_status("active");
    }

    if (subType == "recording") {
        if (!m_bridge->resolveRecordingAgent(subId, endpoint, err)) {
            return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
        }
        framedag::recording_agent::StartRecordingRequest rreq;
        rreq.set_id(subId);
        if (info.has_connection()) {
            rreq.set_container(info.connection().container());
            rreq.set_outputpath(info.connection().url());
        }
        if (wantAudio) {
            auto* s = rreq.mutable_audiosource();
            s->set_id(aId);
            s->set_ip(aIp);
            s->set_port(aPort);
        }
        if (wantVideo) {
            auto* s = rreq.mutable_videosource();
            s->set_id(vId);
            s->set_ip(vIp);
            s->set_port(vPort);
        }
        framedag::recording_agent::RecordingInfo rrep;
        if (!m_bridge->startRecording(endpoint, rreq, rrep, err)) {
            return grpc::Status(grpc::StatusCode::INTERNAL, err);
        }
        entry.proto.set_storage(rrep.outputpath());
    } else if (subType == "streaming") {
        if (!m_bridge->resolveStreamingAgent(subId, endpoint, err)) {
            return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
        }
        framedag::streaming_agent::StreamingOutRequest sreq;
        sreq.set_id(subId);
        if (info.has_connection()) {
            sreq.set_url(info.connection().url());
            sreq.set_format(info.connection().container().empty()
                                ? info.connection().protocol()
                                : info.connection().container());
            if (info.connection().has_parameters()) {
                if (info.connection().parameters().has_hlstime()) {
                    sreq.set_hlstime(info.connection().parameters().hlstime());
                }
                if (info.connection().parameters().has_hlslistsize()) {
                    sreq.set_hlslistsize(info.connection().parameters().hlslistsize());
                }
            }
        }
        if (wantAudio) {
            auto* s = sreq.mutable_audiosource();
            s->set_id(aId);
            s->set_ip(aIp);
            s->set_port(aPort);
        }
        if (wantVideo) {
            auto* s = sreq.mutable_videosource();
            s->set_id(vId);
            s->set_ip(vIp);
            s->set_port(vPort);
        }
        framedag::streaming_agent::StreamingSessionInfo srep;
        if (!m_bridge->startStreamingOut(endpoint, sreq, srep, err)) {
            return grpc::Status(grpc::StatusCode::INTERNAL, err);
        }
        entry.proto.set_url(srep.url());
    } else if (subType == "analytics") {
        if (!m_bridge->resolveAnalyticsAgent(subId, endpoint, err)) {
            return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
        }
        framedag::analytics_agent::StartAnalysisRequest areq;
        areq.set_id(subId);
        if (info.has_connection() && !info.connection().protocol().empty()) {
            areq.set_algorithm(info.connection().protocol());
        }
        if (wantAudio) {
            auto* s = areq.mutable_audiosource();
            s->set_id(aId);
            s->set_ip(aIp);
            s->set_port(aPort);
        }
        if (wantVideo) {
            auto* s = areq.mutable_videosource();
            s->set_id(vId);
            s->set_ip(vIp);
            s->set_port(vPort);
        }
        framedag::analytics_agent::AnalysisSessionInfo arep;
        if (!m_bridge->startAnalysis(endpoint, areq, arep, err)) {
            return grpc::Status(grpc::StatusCode::INTERNAL, err);
        }
        entry.proto.set_analytics(arep.algorithm());
    } else if (subType == "platform") {
        std::string agentId;
        const std::string targetAgent =
            info.agent_id().empty() ? std::string() : info.agent_id();
        const std::string task = info.platform_stream_id().empty() ? subId
                                                                   : info.platform_stream_id();
        if (!m_bridge->resolvePlatformAgent(targetAgent, task, endpoint, agentId, err)) {
            return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
        }
        framedag::platform_agent::StartMediaSessionRequest preq;
        preq.set_id(subId);
        preq.set_platform_stream_id(info.platform_stream_id().empty()
                                        ? subId
                                        : info.platform_stream_id());
        preq.set_session_id(request->sessionid());
        if (wantVideo && !info.media().video().from().empty()) {
            preq.set_from_media_stream_id(info.media().video().from());
        } else if (wantAudio && !info.media().audio().from().empty()) {
            preq.set_from_media_stream_id(info.media().audio().from());
        }
        if (wantAudio) {
            auto* s = preq.mutable_audiosource();
            s->set_id(aId);
            s->set_ip(aIp);
            s->set_port(aPort);
        }
        if (wantVideo) {
            auto* s = preq.mutable_videosource();
            s->set_id(vId);
            s->set_ip(vIp);
            s->set_port(vPort);
        }
        preq.set_enableaudio(wantAudio);
        preq.set_enablevideo(wantVideo);
        preq.set_generation(info.generation());
        if (!info.options_json().empty()) preq.set_optionsjson(info.options_json());
        framedag::platform_agent::MediaSessionInfo prep;
        if (!m_bridge->startPlatformMediaSession(endpoint, preq, prep, err)) {
            return grpc::Status(grpc::StatusCode::INTERNAL, err);
        }
        auto* pinfo = entry.proto.mutable_platform();
        pinfo->set_platform_stream_id(preq.platform_stream_id());
        pinfo->set_from_media_stream_id(preq.from_media_stream_id());
        pinfo->set_agent_id(agentId.empty() ? endpoint : agentId);
        pinfo->set_status(prep.status().empty() ? "connecting" : prep.status());
    } else {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "Unsupported server-side mediaSubscription type: " + subType);
    }

    entry.serverSubEndpoint = endpoint;
    {
        std::scoped_lock lock(m_mutex);
        m_mediaSubscriptions[subId] = entry;
    }
    *response = entry.proto;
    return grpc::Status::OK;
}

grpc::Status MediaHubService::GetSipCalls(
    grpc::ServerContext* /*context*/,
    const framedag::Empty* /*request*/,
    framedag::media_hub::SipCallsReply* response)
{
    std::string endpoint, err;
    if (!m_bridge->resolveSipGateway("list", endpoint, err)) {
        return grpc::Status::OK;
    }
    framedag::sip_gateway::SipCallList list;
    if (m_bridge->sipListCalls(endpoint, list, err)) {
        for (const auto& c : list.calls()) {
            auto* out = response->add_result();
            out->set_id(c.callid());
            out->set_peer(c.peeruri());
            out->set_type(c.direction());
            out->set_input(c.inboundstreamid());
        }
    }
    return grpc::Status::OK;
}

grpc::Status MediaHubService::GetSipCall(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::media_hub::SipCall* response)
{
    std::string endpoint, err;
    if (!m_bridge->resolveSipGateway(request->id(), endpoint, err)) {
        return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
    }
    framedag::sip_gateway::SipCallList list;
    if (!m_bridge->sipListCalls(endpoint, list, err)) {
        return grpc::Status(grpc::StatusCode::INTERNAL, err);
    }
    for (const auto& c : list.calls()) {
        if (c.callid() == request->id()) {
            response->set_id(c.callid());
            response->set_peer(c.peeruri());
            response->set_type(c.direction());
            response->set_input(c.inboundstreamid());
            return grpc::Status::OK;
        }
    }
    return grpc::Status(grpc::StatusCode::NOT_FOUND, "SIP call not found");
}

grpc::Status MediaHubService::makeSipCall(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::MakeSipCallRequest* request,
    framedag::media_hub::SipCall* response)
{
    std::string endpoint, err;
    if (!m_bridge->resolveSipGateway(request->id(), endpoint, err)) {
        return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
    }

    framedag::sip_gateway::SipMakeCallRequest sreq;
    const std::string callId = request->id().empty()
                                   ? ("sip_" + std::to_string(m_extIdCounter.fetch_add(1)))
                                   : request->id();
    sreq.set_callid(callId);
    sreq.set_peeruri(request->peer());
    sreq.set_audioin(request->mediain().audio());
    sreq.set_videoin(request->mediain().video());

    {
        std::scoped_lock lock(m_mutex);
        sreq.set_sessionid(m_sessionId);
        std::string id, ip;
        int32_t port = 0;
        if (request->has_mediaout() && request->mediaout().has_audio() &&
            resolveMediaStreamInternalSourceLocked(request->mediaout().audio().from(), false, id, ip, port)) {
            auto* s = sreq.mutable_audiosource();
            s->set_id(id);
            s->set_ip(ip);
            s->set_port(port);
        }
        if (request->has_mediaout() && request->mediaout().has_video() &&
            resolveMediaStreamInternalSourceLocked(request->mediaout().video().from(), true, id, ip, port)) {
            auto* s = sreq.mutable_videosource();
            s->set_id(id);
            s->set_ip(ip);
            s->set_port(port);
        }
    }

    framedag::sip_gateway::SipCallInfo srep;
    if (!m_bridge->sipMakeCall(endpoint, sreq, srep, err)) {
        return grpc::Status(grpc::StatusCode::INTERNAL, err);
    }

    {
        std::scoped_lock lock(m_mutex);
        m_sipCallEndpoints[srep.callid()] = endpoint;
    }

    if (!srep.inboundstreamid().empty() && srep.internalport() > 0) {
        registerExternalMediaStreamForCascade(
            srep.inboundstreamid(), srep.internalip(), srep.internalport(),
            request->mediain().audio(), request->mediain().video());
    }

    response->set_id(srep.callid());
    response->set_peer(srep.peeruri());
    response->set_type(srep.direction());
    response->set_input(srep.inboundstreamid());
    return grpc::Status::OK;
}

grpc::Status MediaHubService::controlSipCall(
    grpc::ServerContext*, const framedag::media_hub::ManageControlRequest*,
    framedag::media_hub::SipCall*)
{
    return grpc::Status(grpc::StatusCode::UNIMPLEMENTED, "Use external SipGateway RPCs for call control");
}

grpc::Status MediaHubService::endSipCall(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::SimpleReply* response)
{
    std::string endpoint, err;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_sipCallEndpoints.find(request->id());
        if (it != m_sipCallEndpoints.end()) {
            endpoint = it->second;
            m_sipCallEndpoints.erase(it);
        }
    }
    if (endpoint.empty() && !m_bridge->resolveSipGateway(request->id(), endpoint, err)) {
        return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
    }
    if (!m_bridge->sipEndCall(endpoint, request->id(), err)) {
        return grpc::Status(grpc::StatusCode::INTERNAL, err);
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::ValidateWebTransportToken(
    grpc::ServerContext*, const framedag::media_hub::TokenInfo*,
    framedag::media_hub::TokenInfo*)
{
    return grpc::Status(grpc::StatusCode::UNIMPLEMENTED, "WebTransport excluded in current scope");
}

grpc::Status MediaHubService::PostWebTransportTokenResult(
    grpc::ServerContext*, const framedag::media_hub::TokenInfo*, framedag::SimpleReply*)
{
    return grpc::Status(grpc::StatusCode::UNIMPLEMENTED, "WebTransport excluded in current scope");
}

// ---------- Cross-Cluster Cascading ----------

grpc::Status MediaHubService::GetMediaStreamInternalAddress(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::AddressReply* response)
{
    std::scoped_lock lock(m_mutex);
    std::string id, ip;
    int32_t port = 0;
    if (!resolveMediaStreamInternalSourceLocked(request->id(), true, id, ip, port) &&
        !resolveMediaStreamInternalSourceLocked(request->id(), false, id, ip, port)) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "MediaStream internal address not found");
    }
    response->set_ip(ip);
    response->set_port(port);
    return grpc::Status::OK;
}

grpc::Status MediaHubService::StartCascade(
    grpc::ServerContext* /*context*/,
    const framedag::media_hub::CascadeRequest* request,
    framedag::media_hub::CascadeInfo* response)
{
    if (request->remotemediahubaddress().empty() || request->remotemediastreamid().empty()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "remoteMediaHubAddress and remoteMediaStreamId are required");
    }

    ensureMediaSessionInitialized(request->remotesessionid().empty() ? "cascade" : request->remotesessionid());

    const std::string cascadeId = request->id().empty()
                                      ? ("cas_" + std::to_string(m_extIdCounter.fetch_add(1)))
                                      : request->id();
    const std::string localMediaStreamId = "cascade_" + cascadeId;

    std::string remoteIp, err;
    int32_t remotePort = 0;
    framedag::media_hub::MediaStream remoteInfo;
    if (!m_bridge->getRemoteStreamAddress(
            request->remotemediahubaddress(), request->remotemediastreamid(),
            remoteIp, remotePort, &remoteInfo, err)) {
        return grpc::Status(grpc::StatusCode::UNAVAILABLE, err);
    }

    if (!m_cascadeBridge->startPull(
            cascadeId, remoteIp, static_cast<uint16_t>(remotePort),
            request->remotemediastreamid(), localMediaStreamId,
            request->usetls(), request->tlscafile(), err)) {
        return grpc::Status(grpc::StatusCode::INTERNAL, err);
    }

    MediaStreamEntry entry;
    entry.proto = remoteInfo;
    entry.proto.set_id(localMediaStreamId);
    entry.proto.set_type("forward");
    entry.proto.mutable_info()->set_type("cascade");
    entry.internalIp = m_cascadeBridge->listeningIp();
    entry.internalPort = static_cast<int32_t>(m_cascadeBridge->listeningPort());
    entry.cascadeId = cascadeId;
    if (entry.proto.media().tracks_size() == 0) {
        auto* a = entry.proto.mutable_media()->add_tracks();
        a->set_id(localMediaStreamId + "-a0");
        a->set_type("audio");
        a->set_status("active");
        a->mutable_format()->set_codec("opus_48000_2");
        auto* v = entry.proto.mutable_media()->add_tracks();
        v->set_id(localMediaStreamId + "-v0");
        v->set_type("video");
        v->set_status("active");
        v->mutable_format()->set_codec("vp8");
    }

    CascadeEntry cas;
    cas.localMediaStreamId = localMediaStreamId;
    cas.proto.set_id(cascadeId);
    cas.proto.set_remotemediahubaddress(request->remotemediahubaddress());
    cas.proto.set_remotemediastreamid(request->remotemediastreamid());
    cas.proto.set_localmediastreamid(localMediaStreamId);
    cas.proto.set_status("active");

    std::string sessionId;
    {
        std::scoped_lock lock(m_mutex);
        sessionId = m_sessionId;
        m_mediaStreams[localMediaStreamId] = entry;
        m_cascades[cascadeId] = cas;
    }

    framedag::media_hub::SignalingNotification notif;
    notif.set_name("media_stream");
    notif.set_session(sessionId);
    notif.set_data(json{
        {"status", "add"},
        {"id", localMediaStreamId},
        {"data", json::parse(mediaStreamToJson(entry.proto))},
    }.dump());
    broadcastNotification(notif);

    *response = cas.proto;
    return grpc::Status::OK;
}

grpc::Status MediaHubService::StopCascade(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::SimpleReply* response)
{
    std::string localMediaStreamId;
    std::string sessionId;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_cascades.find(request->id());
        if (it == m_cascades.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Cascade session not found");
        }
        localMediaStreamId = it->second.localMediaStreamId;
        sessionId = m_sessionId;
        m_cascades.erase(it);
        m_mediaStreams.erase(localMediaStreamId);
    }

    m_cascadeBridge->stopPull(request->id());

    framedag::media_hub::SignalingNotification notif;
    notif.set_name("media_stream");
    notif.set_session(sessionId);
    notif.set_data(json{
        {"status", "remove"},
        {"id", localMediaStreamId},
    }.dump());
    broadcastNotification(notif);

    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status MediaHubService::GetCascades(
    grpc::ServerContext* /*context*/,
    const framedag::Empty* /*request*/,
    framedag::media_hub::CascadesReply* response)
{
    std::scoped_lock lock(m_mutex);
    for (const auto& [id, cas] : m_cascades) {
        (void)id;
        *response->add_result() = cas.proto;
    }
    return grpc::Status::OK;
}

} // namespace framedag_media_hub

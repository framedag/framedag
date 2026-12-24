// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "MediaAgentBridge.h"

namespace framedag_media_hub {

DEFINE_LOGGER(MediaAgentBridge, "framedag.MediaAgentBridge");

MediaAgentBridge::MediaAgentBridge(MediaHubConfig config)
    : m_config(std::move(config))
{
}

MediaAgentBridge::~MediaAgentBridge()
{
    stopAllListeners();
}

void MediaAgentBridge::stopAllListeners()
{
    m_stopping.store(true, std::memory_order_release);
    std::unordered_map<std::string, std::unique_ptr<StreamListener>> listeners;
    {
        std::scoped_lock lock(m_listenerMutex);
        listeners.swap(m_listeners);
    }
    for (auto& [key, l] : listeners) {
        (void)key;
        if (l && l->ctx) {
            l->ctx->TryCancel();
        }
    }
    for (auto& [key, l] : listeners) {
        (void)key;
        if (l && l->thread.joinable()) {
            l->thread.join();
        }
    }
}

std::shared_ptr<grpc::Channel> MediaAgentBridge::getOrCreateChannel(const std::string& endpoint)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_channels.find(endpoint);
    if (it != m_channels.end()) {
        return it->second;
    }
    auto ch = grpc::CreateChannel(endpoint, grpc::InsecureChannelCredentials());
    m_channels[endpoint] = ch;
    return ch;
}

framedag::cluster_manager::ClusterManager::Stub* MediaAgentBridge::clusterStub()
{
    if (m_config.clusterManagerAddress.empty()) {
        return nullptr;
    }
    std::scoped_lock lock(m_mutex);
    if (!m_clusterStub) {
        auto ch = grpc::CreateChannel(
            m_config.clusterManagerAddress, grpc::InsecureChannelCredentials());
        m_channels[m_config.clusterManagerAddress] = ch;
        m_clusterStub = framedag::cluster_manager::ClusterManager::NewStub(ch);
    }
    return m_clusterStub.get();
}

std::unique_ptr<framedag::webrtc_agent::WebRTCAgent::Stub> MediaAgentBridge::webrtcStub(
    const std::string& endpoint)
{
    return framedag::webrtc_agent::WebRTCAgent::NewStub(getOrCreateChannel(endpoint));
}

std::unique_ptr<framedag::audio_agent::AudioAgent::Stub> MediaAgentBridge::audioStub(
    const std::string& endpoint)
{
    return framedag::audio_agent::AudioAgent::NewStub(getOrCreateChannel(endpoint));
}

std::unique_ptr<framedag::video_agent::VideoAgent::Stub> MediaAgentBridge::videoStub(
    const std::string& endpoint)
{
    return framedag::video_agent::VideoAgent::NewStub(getOrCreateChannel(endpoint));
}

bool MediaAgentBridge::scheduleAgent(const std::string& purpose,
                                     const std::string& task,
                                     std::string& endpointOut,
                                     std::string& errorOut)
{
    auto* stub = clusterStub();
    if (!stub) {
        errorOut = "cluster manager not configured";
        return false;
    }
    grpc::ClientContext ctx;
    framedag::cluster_manager::ScheduleRequest req;
    req.set_purpose(purpose);
    req.set_task(task);
    req.set_reservetime(60000);
    framedag::cluster_manager::JoinInfo reply;
    auto st = stub->Schedule(&ctx, req, &reply);
    if (!st.ok()) {
        errorOut = st.error_message();
        return false;
    }
    const int port = reply.info().grpcport() > 0 ? reply.info().grpcport() : reply.info().port();
    if (reply.info().ip().empty() || port <= 0) {
        errorOut = "invalid worker endpoint from cluster manager";
        return false;
    }
    endpointOut = reply.info().ip() + ":" + std::to_string(port);
    return true;
}

bool MediaAgentBridge::registerMediaHubWorker(const std::string& sessionId, std::string& errorOut)
{
    auto* stub = clusterStub();
    if (!stub) {
        return false;
    }
    grpc::ClientContext ctx;
    framedag::cluster_manager::JoinInfo req;
    req.set_id(m_config.workerId);
    req.set_purpose("media_hub");
    auto* info = req.mutable_info();
    info->set_ip(m_config.grpcIp);
    info->set_grpcport(static_cast<int32_t>(m_config.grpcPort));
    info->set_maxload(1.0);
    info->set_load(0.1);
    info->set_state(2);
    framedag::cluster_manager::JoinReply reply;
    auto st = stub->Join(&ctx, req, &reply);
    if (!st.ok()) {
        errorOut = st.error_message();
        return false;
    }
    m_registeredInCluster = true;
    if (!sessionId.empty()) {
        grpc::ClientContext pctx;
        framedag::cluster_manager::TaskRequest treq;
        treq.set_id(m_config.workerId);
        treq.set_purpose("media_hub");
        treq.add_tasks(sessionId);
        framedag::SimpleReply srep;
        stub->PickUpTasks(&pctx, treq, &srep);
    }
    return true;
}

void MediaAgentBridge::sendClusterKeepAlive()
{
    auto* stub = clusterStub();
    if (!stub || !m_registeredInCluster) {
        return;
    }
    grpc::ClientContext ctx;
    framedag::cluster_manager::TaskRequest req;
    req.set_id(m_config.workerId);
    framedag::SimpleReply rep;
    stub->KeepAlive(&ctx, req, &rep);
}

void MediaAgentBridge::unregisterMediaHubWorker()
{
    auto* stub = clusterStub();
    if (!stub || !m_registeredInCluster) {
        return;
    }
    grpc::ClientContext ctx;
    framedag::cluster_manager::TaskRequest req;
    req.set_id(m_config.workerId);
    framedag::SimpleReply rep;
    stub->Quit(&ctx, req, &rep);
    m_registeredInCluster = false;
}

// ---------- WebRTC Agent ----------

bool MediaAgentBridge::resolveWebRtcAgent(const std::string& task,
                                          std::string& endpointOut,
                                          std::string& err)
{
    if (!m_config.clusterManagerAddress.empty() &&
        scheduleAgent("webrtc", task, endpointOut, err)) {
        return true;
    }
    if (!m_config.webrtcAgentAddress.empty()) {
        endpointOut = m_config.webrtcAgentAddress;
        err.clear();
        return true;
    }
    if (err.empty()) {
        err = "no webrtc agent configured or available";
    }
    return false;
}

bool MediaAgentBridge::createTransport(const std::string& endpoint,
                                       const std::string& transportId,
                                       const std::string& controller,
                                       std::string& err)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::webrtc_agent::TransportRequest req;
    req.set_id(transportId);
    req.set_controller(controller);
    framedag::SimpleReply rep;
    auto st = stub->CreateTransport(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::destroyTransport(const std::string& endpoint,
                                        const std::string& transportId)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(transportId);
    framedag::SimpleReply rep;
    return stub->DestroyTransport(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::processSignaling(const std::string& endpoint,
                                        const std::string& transportId,
                                        const framedag::webrtc_agent::SignalingMessage& sig,
                                        std::string& err)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::webrtc_agent::SignalingRequest req;
    req.set_id(transportId);
    *req.mutable_signaling() = sig;
    framedag::SimpleReply rep;
    auto st = stub->ProcessSignaling(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::webrtcPublish(const std::string& endpoint,
                                     const std::string& pubId,
                                     const std::string& transportId,
                                     const std::vector<WebRtcTrackSpec>& tracks,
                                     const std::string& owner,
                                     std::string& err)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::PublishRequest req;
    req.set_id(pubId);
    req.set_type("webrtc");
    framedag::webrtc_agent::RequestOption opt;
    opt.set_transportid(transportId);
    opt.set_owner(owner);
    for (const auto& t : tracks) {
        auto* tr = opt.add_tracks();
        tr->set_mid(t.mid);
        tr->set_type(t.type);
    }
    req.mutable_option()->PackFrom(opt);
    framedag::PublishReply rep;
    auto st = stub->Publish(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::webrtcUnpublish(const std::string& endpoint, const std::string& pubId)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::UnpublishRequest req;
    req.set_id(pubId);
    framedag::SimpleReply rep;
    return stub->Unpublish(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::webrtcSubscribe(const std::string& endpoint,
                                       const std::string& subId,
                                       const std::string& transportId,
                                       const std::vector<WebRtcTrackSpec>& tracks,
                                       std::string& err)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::SubscribeRequest req;
    req.set_id(subId);
    req.set_type("webrtc");
    framedag::webrtc_agent::RequestOption opt;
    opt.set_transportid(transportId);
    for (const auto& t : tracks) {
        auto* tr = opt.add_tracks();
        tr->set_mid(t.mid);
        tr->set_type(t.type);
        if (!t.from.empty()) {
            tr->set_from(t.from);
        }
    }
    req.mutable_option()->PackFrom(opt);
    framedag::SubscribeReply rep;
    auto st = stub->Subscribe(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::webrtcUnsubscribe(const std::string& endpoint, const std::string& subId)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::UnsubscribeRequest req;
    req.set_id(subId);
    framedag::SimpleReply rep;
    return stub->Unsubscribe(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::webrtcLinkup(const std::string& endpoint,
                                    const std::string& subId,
                                    const InternalTrackEndpoint* audioSrc,
                                    const InternalTrackEndpoint* videoSrc,
                                    std::string& err)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::LinkupRequest req;
    req.set_id(subId);
    if (audioSrc && !audioSrc->id.empty()) {
        auto* a = req.mutable_from()->mutable_audio();
        a->set_id(audioSrc->id);
        if (!audioSrc->ip.empty()) {
            a->set_ip(audioSrc->ip);
            a->set_port(audioSrc->port);
        }
    }
    if (videoSrc && !videoSrc->id.empty()) {
        auto* v = req.mutable_from()->mutable_video();
        v->set_id(videoSrc->id);
        if (!videoSrc->ip.empty()) {
            v->set_ip(videoSrc->ip);
            v->set_port(videoSrc->port);
        }
    }
    framedag::SimpleReply rep;
    auto st = stub->Linkup(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::webrtcCutoff(const std::string& endpoint, const std::string& subId)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::CutoffRequest req;
    req.set_id(subId);
    framedag::SimpleReply rep;
    return stub->Cutoff(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::webrtcSessionControl(const std::string& endpoint,
                                            const std::string& sessionId,
                                            const std::string& direction,
                                            const std::string& action,
                                            const std::vector<std::string>& tracks,
                                            std::string& err)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::webrtc_agent::ControlRequest req;
    req.set_id(sessionId);
    req.set_direction(direction);
    req.set_action(action);
    for (const auto& t : tracks) {
        req.add_tracks(t);
    }
    framedag::SimpleReply rep;
    auto st = stub->SessionControl(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::webrtcGetInternalAddress(const std::string& endpoint,
                                                std::string& ipOut,
                                                int32_t& portOut,
                                                std::string& err)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    framedag::AddressReply rep;
    auto st = stub->GetInternalAddress(&ctx, framedag::Empty{}, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    ipOut = rep.ip();
    portOut = rep.port();
    return true;
}

// ---------- Audio Agent ----------

bool MediaAgentBridge::resolveAudioAgent(const std::string& task,
                                         std::string& endpointOut,
                                         std::string& err)
{
    if (!m_config.clusterManagerAddress.empty() &&
        scheduleAgent("audio", task, endpointOut, err)) {
        return true;
    }
    if (!m_config.audioAgentAddress.empty()) {
        endpointOut = m_config.audioAgentAddress;
        err.clear();
        return true;
    }
    if (err.empty()) {
        err = "no audio agent configured or available";
    }
    return false;
}

bool MediaAgentBridge::initAudioMixer(const std::string& endpoint,
                                      const std::string& sessionId,
                                      const std::string& label,
                                      std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::InitRequest req;
    req.set_id(sessionId + "-" + label);
    req.set_type("mixing");
    req.set_domain(sessionId);
    framedag::audio_agent::RequestOption opt;
    opt.set_label(label);
    req.mutable_option()->PackFrom(opt);
    framedag::audio_agent::InitReply rep;
    auto st = stub->Init(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::deinitAudioMixer(const std::string& endpoint)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::SimpleReply rep;
    return stub->Deinit(&ctx, framedag::Empty{}, &rep).ok();
}

bool MediaAgentBridge::audioAddInput(const std::string& endpoint,
                                     const std::string& mediaStreamId,
                                     const std::string& owner,
                                     const std::string& codec,
                                     std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::AddInputRequest req;
    req.set_id(mediaStreamId);
    req.set_type("internal");
    req.mutable_media()->mutable_audio()->set_codec(codec.empty() ? "opus_48000_2" : codec);
    framedag::audio_agent::RequestOption opt;
    opt.set_label(owner);
    req.mutable_option()->PackFrom(opt);
    framedag::SimpleReply rep;
    auto st = stub->AddInput(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::audioRemoveInput(const std::string& endpoint, const std::string& mediaStreamId)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::RemoveInputRequest req;
    req.set_id(mediaStreamId);
    framedag::SimpleReply rep;
    return stub->RemoveInput(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::audioLinkup(const std::string& endpoint,
                                   const std::string& mediaStreamId,
                                   const InternalTrackEndpoint& audioSrc,
                                   std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::LinkupRequest req;
    req.set_id(mediaStreamId);
    auto* a = req.mutable_from()->mutable_audio();
    a->set_id(audioSrc.id);
    if (!audioSrc.ip.empty()) {
        a->set_ip(audioSrc.ip);
        a->set_port(audioSrc.port);
    }
    framedag::SimpleReply rep;
    auto st = stub->Linkup(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::audioCutoff(const std::string& endpoint, const std::string& mediaStreamId)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::CutoffRequest req;
    req.set_id(mediaStreamId);
    framedag::SimpleReply rep;
    return stub->Cutoff(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::audioGenerate(const std::string& endpoint,
                                     const std::string& forWhom,
                                     const std::string& codec,
                                     std::string& outStreamId,
                                     std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::GenerateRequest req;
    req.set_id(forWhom);
    req.mutable_media()->mutable_audio()->mutable_format()->set_codec(
        codec.empty() ? "opus_48000_2" : codec);
    framedag::GenerateReply rep;
    auto st = stub->Generate(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    outStreamId = rep.id();
    return true;
}

bool MediaAgentBridge::audioDegenerate(const std::string& endpoint, const std::string& outStreamId)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::DegenerateRequest req;
    req.set_id(outStreamId);
    framedag::SimpleReply rep;
    return stub->Degenerate(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::audioGetInternalAddress(const std::string& endpoint,
                                               std::string& ipOut,
                                               int32_t& portOut,
                                               std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    framedag::AddressReply rep;
    auto st = stub->GetInternalAddress(&ctx, framedag::Empty{}, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    ipOut = rep.ip();
    portOut = rep.port();
    return true;
}

// ---------- Video Agent ----------

bool MediaAgentBridge::resolveVideoAgent(const std::string& task,
                                         std::string& endpointOut,
                                         std::string& err)
{
    if (!m_config.clusterManagerAddress.empty() &&
        scheduleAgent("video", task, endpointOut, err)) {
        return true;
    }
    if (!m_config.videoAgentAddress.empty()) {
        endpointOut = m_config.videoAgentAddress;
        err.clear();
        return true;
    }
    if (err.empty()) {
        err = "no video agent configured or available";
    }
    return false;
}

bool MediaAgentBridge::initVideoMixer(const std::string& endpoint,
                                      const std::string& sessionId,
                                      const std::string& label,
                                      int width,
                                      int height,
                                      int fps,
                                      std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::InitRequest req;
    req.set_id(sessionId + "-" + label);
    req.set_type("mixing");
    req.set_domain(sessionId);
    framedag::video_agent::RequestOption opt;
    opt.set_label(label);
    auto* params = opt.mutable_init()->mutable_parameters();
    params->mutable_resolution()->set_width(width);
    params->mutable_resolution()->set_height(height);
    params->set_framerate(fps);
    params->set_keyframeinterval(2);
    req.mutable_option()->PackFrom(opt);
    framedag::video_agent::InitReply rep;
    auto st = stub->Init(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::deinitVideoMixer(const std::string& endpoint)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::SimpleReply rep;
    return stub->Deinit(&ctx, framedag::Empty{}, &rep).ok();
}

bool MediaAgentBridge::videoAddInput(const std::string& endpoint,
                                     const std::string& mediaStreamId,
                                     const std::string& codec,
                                     std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::AddInputRequest req;
    req.set_id(mediaStreamId);
    req.set_type("internal");
    req.mutable_media()->mutable_video()->set_codec(codec.empty() ? "vp8" : codec);
    framedag::SimpleReply rep;
    auto st = stub->AddInput(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::videoRemoveInput(const std::string& endpoint, const std::string& mediaStreamId)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::RemoveInputRequest req;
    req.set_id(mediaStreamId);
    framedag::SimpleReply rep;
    return stub->RemoveInput(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::videoLinkup(const std::string& endpoint,
                                   const std::string& mediaStreamId,
                                   const InternalTrackEndpoint& videoSrc,
                                   std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::LinkupRequest req;
    req.set_id(mediaStreamId);
    auto* v = req.mutable_from()->mutable_video();
    v->set_id(videoSrc.id);
    if (!videoSrc.ip.empty()) {
        v->set_ip(videoSrc.ip);
        v->set_port(videoSrc.port);
    }
    framedag::SimpleReply rep;
    auto st = stub->Linkup(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::videoCutoff(const std::string& endpoint, const std::string& mediaStreamId)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::CutoffRequest req;
    req.set_id(mediaStreamId);
    framedag::SimpleReply rep;
    return stub->Cutoff(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::videoGenerate(const std::string& endpoint,
                                     const std::string& codec,
                                     int width,
                                     int height,
                                     int fps,
                                     std::string& outStreamId,
                                     std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::GenerateRequest req;
    auto* v = req.mutable_media()->mutable_video();
    v->mutable_format()->set_codec(codec.empty() ? "vp8" : codec);
    auto* p = v->mutable_parameters();
    p->mutable_resolution()->set_width(width);
    p->mutable_resolution()->set_height(height);
    p->set_framerate(fps);
    p->set_keyframeinterval(2);
    framedag::GenerateReply rep;
    auto st = stub->Generate(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    outStreamId = rep.id();
    return true;
}

bool MediaAgentBridge::videoDegenerate(const std::string& endpoint, const std::string& outStreamId)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::DegenerateRequest req;
    req.set_id(outStreamId);
    framedag::SimpleReply rep;
    return stub->Degenerate(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::videoSetRegion(const std::string& endpoint,
                                      const std::string& mediaStreamId,
                                      const std::string& regionId,
                                      std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::video_agent::RegionRequest req;
    req.set_streamid(mediaStreamId);
    req.set_regionid(regionId);
    framedag::SimpleReply rep;
    auto st = stub->SetRegion(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::videoSetPrimary(const std::string& endpoint,
                                       const std::string& mediaStreamId,
                                       std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(mediaStreamId);
    framedag::SimpleReply rep;
    auto st = stub->SetPrimary(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::videoGetInternalAddress(const std::string& endpoint,
                                               std::string& ipOut,
                                               int32_t& portOut,
                                               std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    framedag::AddressReply rep;
    auto st = stub->GetInternalAddress(&ctx, framedag::Empty{}, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    ipOut = rep.ip();
    portOut = rep.port();
    return true;
}

// ---------- Background notification listeners ----------

void MediaAgentBridge::startWebRtcListener(const std::string& endpoint,
                                           const std::string& listenerId,
                                           ProgressCallback cb)
{
    const std::string key = "webrtc:" + endpoint;
    std::scoped_lock lock(m_listenerMutex);
    if (m_stopping.load(std::memory_order_acquire) || m_listeners.contains(key)) {
        return;
    }
    auto listener = std::make_unique<StreamListener>();
    listener->ctx = std::make_unique<grpc::ClientContext>();
    grpc::ClientContext* rawCtx = listener->ctx.get();
    auto ch = getOrCreateChannel(endpoint);
    listener->thread = std::jthread([ch, endpoint, listenerId, rawCtx, cb = std::move(cb)] {
        auto stub = framedag::webrtc_agent::WebRTCAgent::NewStub(ch);
        framedag::ListenRequest req;
        req.set_id(listenerId);
        auto reader = stub->ListenToNotifications(rawCtx, req);
        framedag::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (cb) {
                cb(endpoint, notif);
            }
        }
        (void)reader->Finish();
    });
    m_listeners.emplace(key, std::move(listener));
}

void MediaAgentBridge::startAudioListener(const std::string& endpoint,
                                          const std::string& listenerId,
                                          ProgressCallback cb)
{
    const std::string key = "audio:" + endpoint;
    std::scoped_lock lock(m_listenerMutex);
    if (m_stopping.load(std::memory_order_acquire) || m_listeners.contains(key)) {
        return;
    }
    auto listener = std::make_unique<StreamListener>();
    listener->ctx = std::make_unique<grpc::ClientContext>();
    grpc::ClientContext* rawCtx = listener->ctx.get();
    auto ch = getOrCreateChannel(endpoint);
    listener->thread = std::jthread([ch, endpoint, listenerId, rawCtx, cb = std::move(cb)] {
        auto stub = framedag::audio_agent::AudioAgent::NewStub(ch);
        framedag::ListenRequest req;
        req.set_id(listenerId);
        auto reader = stub->ListenToNotifications(rawCtx, req);
        framedag::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (cb) {
                cb(endpoint, notif);
            }
        }
        (void)reader->Finish();
    });
    m_listeners.emplace(key, std::move(listener));
}

void MediaAgentBridge::startVideoListener(const std::string& endpoint,
                                          const std::string& listenerId,
                                          ProgressCallback cb)
{
    const std::string key = "video:" + endpoint;
    std::scoped_lock lock(m_listenerMutex);
    if (m_stopping.load(std::memory_order_acquire) || m_listeners.contains(key)) {
        return;
    }
    auto listener = std::make_unique<StreamListener>();
    listener->ctx = std::make_unique<grpc::ClientContext>();
    grpc::ClientContext* rawCtx = listener->ctx.get();
    auto ch = getOrCreateChannel(endpoint);
    listener->thread = std::jthread([ch, endpoint, listenerId, rawCtx, cb = std::move(cb)] {
        auto stub = framedag::video_agent::VideoAgent::NewStub(ch);
        framedag::ListenRequest req;
        req.set_id(listenerId);
        auto reader = stub->ListenToNotifications(rawCtx, req);
        framedag::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (cb) {
                cb(endpoint, notif);
            }
        }
        (void)reader->Finish();
    });
    m_listeners.emplace(key, std::move(listener));
}

// ---------- Extension Agents ----------

bool MediaAgentBridge::resolveRecordingAgent(const std::string& task,
                                               std::string& endpointOut,
                                               std::string& err)
{
    if (!m_config.clusterManagerAddress.empty() &&
        scheduleAgent("recording", task, endpointOut, err)) {
        return true;
    }
    if (!m_config.recordingAgentAddress.empty()) {
        endpointOut = m_config.recordingAgentAddress;
        err.clear();
        return true;
    }
    if (err.empty()) err = "no recording agent configured or available";
    return false;
}

bool MediaAgentBridge::startRecording(const std::string& endpoint,
                                      const framedag::recording_agent::StartRecordingRequest& req,
                                      framedag::recording_agent::RecordingInfo& repOut,
                                      std::string& err)
{
    auto stub = framedag::recording_agent::RecordingAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    auto st = stub->StartRecording(&ctx, req, &repOut);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::stopRecording(const std::string& endpoint,
                                     const std::string& recId,
                                     std::string& err)
{
    auto stub = framedag::recording_agent::RecordingAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(recId);
    framedag::recording_agent::RecordingInfo rep;
    auto st = stub->StopRecording(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::resolveStreamingAgent(const std::string& task,
                                               std::string& endpointOut,
                                               std::string& err)
{
    if (!m_config.clusterManagerAddress.empty() &&
        scheduleAgent("streaming", task, endpointOut, err)) {
        return true;
    }
    if (!m_config.streamingAgentAddress.empty()) {
        endpointOut = m_config.streamingAgentAddress;
        err.clear();
        return true;
    }
    if (err.empty()) err = "no streaming agent configured or available";
    return false;
}

bool MediaAgentBridge::startStreamingOut(const std::string& endpoint,
                                         const framedag::streaming_agent::StreamingOutRequest& req,
                                         framedag::streaming_agent::StreamingSessionInfo& repOut,
                                         std::string& err)
{
    auto stub = framedag::streaming_agent::StreamingAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    auto st = stub->StartStreamingOut(&ctx, req, &repOut);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::stopStreamingOut(const std::string& endpoint,
                                        const std::string& id,
                                        std::string& err)
{
    auto stub = framedag::streaming_agent::StreamingAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(id);
    framedag::SimpleReply rep;
    auto st = stub->StopStreamingOut(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::startStreamingIn(const std::string& endpoint,
                                        const framedag::streaming_agent::StreamingInAgentRequest& req,
                                        framedag::streaming_agent::StreamingSessionInfo& repOut,
                                        std::string& err)
{
    auto stub = framedag::streaming_agent::StreamingAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    auto st = stub->StartStreamingIn(&ctx, req, &repOut);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::stopStreamingIn(const std::string& endpoint,
                                       const std::string& id,
                                       std::string& err)
{
    auto stub = framedag::streaming_agent::StreamingAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(id);
    framedag::SimpleReply rep;
    auto st = stub->StopStreamingIn(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::resolveAnalyticsAgent(const std::string& task,
                                               std::string& endpointOut,
                                               std::string& err)
{
    if (!m_config.clusterManagerAddress.empty() &&
        scheduleAgent("analytics", task, endpointOut, err)) {
        return true;
    }
    if (!m_config.analyticsAgentAddress.empty()) {
        endpointOut = m_config.analyticsAgentAddress;
        err.clear();
        return true;
    }
    if (err.empty()) err = "no analytics agent configured or available";
    return false;
}

bool MediaAgentBridge::startAnalysis(const std::string& endpoint,
                                     const framedag::analytics_agent::StartAnalysisRequest& req,
                                     framedag::analytics_agent::AnalysisSessionInfo& repOut,
                                     std::string& err)
{
    auto stub = framedag::analytics_agent::AnalyticsAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    auto st = stub->StartAnalysis(&ctx, req, &repOut);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::stopAnalysis(const std::string& endpoint,
                                    const std::string& id,
                                    std::string& err)
{
    auto stub = framedag::analytics_agent::AnalyticsAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(id);
    framedag::SimpleReply rep;
    auto st = stub->StopAnalysis(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}


bool MediaAgentBridge::resolvePlatformAgent(const std::string& targetAgentId,
                                            const std::string& task,
                                            std::string& endpointOut,
                                            std::string& agentIdOut,
                                            std::string& err)
{
    if (auto* stub = clusterStub()) {
        if (!targetAgentId.empty()) {
            grpc::ClientContext ctx;
            framedag::cluster_manager::TaskRequest req;
            req.set_id(targetAgentId);
            framedag::cluster_manager::JoinInfo info;
            auto st = stub->GetWorkerAttr(&ctx, req, &info);
            if (st.ok()) {
                const int port = info.info().grpcport() > 0 ? info.info().grpcport()
                                                           : info.info().port();
                if (!info.info().ip().empty() && port > 0) {
                    endpointOut = info.info().ip() + ":" + std::to_string(port);
                    agentIdOut = info.id().empty() ? targetAgentId : info.id();
                    return true;
                }
            }
            err = "platform agent not found in cluster: " + targetAgentId;
            return false;
        }
        if (scheduleAgent("platform", task, endpointOut, err)) {
            agentIdOut.clear();
            return true;
        }
    }
    if (!m_config.platformAgentAddress.empty()) {
        endpointOut = m_config.platformAgentAddress;
        agentIdOut = targetAgentId;
        err.clear();
        return true;
    }
    if (err.empty()) err = "no platform agent configured or available";
    return false;
}

bool MediaAgentBridge::startPlatformMediaSession(
    const std::string& endpoint,
    const framedag::platform_agent::StartMediaSessionRequest& req,
    framedag::platform_agent::MediaSessionInfo& repOut,
    std::string& err)
{
    auto stub = framedag::platform_agent::PlatformAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    auto st = stub->StartMediaSession(&ctx, req, &repOut);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::stopPlatformMediaSession(const std::string& endpoint,
                                                const std::string& id,
                                                std::string& err)
{
    auto stub = framedag::platform_agent::PlatformAgent::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(id);
    framedag::SimpleReply rep;
    auto st = stub->StopMediaSession(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::resolveSipGateway(const std::string& task,
                                           std::string& endpointOut,
                                           std::string& err)
{
    if (!m_config.clusterManagerAddress.empty() &&
        scheduleAgent("sip", task, endpointOut, err)) {
        return true;
    }
    if (!m_config.sipGatewayAddress.empty()) {
        endpointOut = m_config.sipGatewayAddress;
        err.clear();
        return true;
    }
    if (err.empty()) err = "no sip gateway configured or available";
    return false;
}

bool MediaAgentBridge::sipMakeCall(const std::string& endpoint,
                                   const framedag::sip_gateway::SipMakeCallRequest& req,
                                   framedag::sip_gateway::SipCallInfo& repOut,
                                   std::string& err)
{
    auto stub = framedag::sip_gateway::SipGateway::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    auto st = stub->MakeCall(&ctx, req, &repOut);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::sipEndCall(const std::string& endpoint,
                                  const std::string& callId,
                                  std::string& err)
{
    auto stub = framedag::sip_gateway::SipGateway::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(callId);
    framedag::SimpleReply rep;
    auto st = stub->EndCall(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::sipListCalls(const std::string& endpoint,
                                    framedag::sip_gateway::SipCallList& repOut,
                                    std::string& err)
{
    auto stub = framedag::sip_gateway::SipGateway::NewStub(getOrCreateChannel(endpoint));
    grpc::ClientContext ctx;
    auto st = stub->ListCalls(&ctx, framedag::Empty{}, &repOut);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::getRemoteStreamAddress(const std::string& remoteConfEndpoint,
                                              const std::string& mediaStreamId,
                                              std::string& ipOut,
                                              int32_t& portOut,
                                              framedag::media_hub::MediaStream* infoOut,
                                              std::string& err)
{
    auto stub = framedag::media_hub::MediaHub::NewStub(getOrCreateChannel(remoteConfEndpoint));
    if (infoOut) {
        grpc::ClientContext ictx;
        framedag::IdRequest ireq;
        ireq.set_id(mediaStreamId);
        (void)stub->GetMediaStreamInfo(&ictx, ireq, infoOut);
    }
    grpc::ClientContext ctx;
    framedag::IdRequest req;
    req.set_id(mediaStreamId);
    framedag::AddressReply rep;
    auto st = stub->GetMediaStreamInternalAddress(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    ipOut = rep.ip();
    portOut = rep.port();
    return !ipOut.empty() && portOut > 0;
}

} // namespace framedag_media_hub

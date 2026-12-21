// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "MediaAgentBridge.h"

namespace owt_conference {

DEFINE_LOGGER(MediaAgentBridge, "owt.MediaAgentBridge");

MediaAgentBridge::MediaAgentBridge(ConferenceAgentConfig config)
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
        std::lock_guard<std::mutex> lock(m_listenerMutex);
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
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_channels.find(endpoint);
    if (it != m_channels.end()) {
        return it->second;
    }
    auto ch = grpc::CreateChannel(endpoint, grpc::InsecureChannelCredentials());
    m_channels[endpoint] = ch;
    return ch;
}

owt::cluster_manager::ClusterManager::Stub* MediaAgentBridge::clusterStub()
{
    if (m_config.clusterManagerAddress.empty()) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_clusterStub) {
        auto ch = grpc::CreateChannel(
            m_config.clusterManagerAddress, grpc::InsecureChannelCredentials());
        m_channels[m_config.clusterManagerAddress] = ch;
        m_clusterStub = owt::cluster_manager::ClusterManager::NewStub(ch);
    }
    return m_clusterStub.get();
}

std::unique_ptr<owt::webrtc_agent::WebRTCAgent::Stub> MediaAgentBridge::webrtcStub(
    const std::string& endpoint)
{
    return owt::webrtc_agent::WebRTCAgent::NewStub(getOrCreateChannel(endpoint));
}

std::unique_ptr<owt::audio_agent::AudioAgent::Stub> MediaAgentBridge::audioStub(
    const std::string& endpoint)
{
    return owt::audio_agent::AudioAgent::NewStub(getOrCreateChannel(endpoint));
}

std::unique_ptr<owt::video_agent::VideoAgent::Stub> MediaAgentBridge::videoStub(
    const std::string& endpoint)
{
    return owt::video_agent::VideoAgent::NewStub(getOrCreateChannel(endpoint));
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
    owt::cluster_manager::ScheduleRequest req;
    req.set_purpose(purpose);
    req.set_task(task);
    req.set_reservetime(60000);
    owt::cluster_manager::JoinInfo reply;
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

bool MediaAgentBridge::registerConferenceWorker(const std::string& roomId, std::string& errorOut)
{
    auto* stub = clusterStub();
    if (!stub) {
        return false;
    }
    grpc::ClientContext ctx;
    owt::cluster_manager::JoinInfo req;
    req.set_id(m_config.workerId);
    req.set_purpose("conference");
    auto* info = req.mutable_info();
    info->set_ip(m_config.grpcIp);
    info->set_grpcport(static_cast<int32_t>(m_config.grpcPort));
    info->set_maxload(1.0);
    info->set_load(0.1);
    info->set_state(2);
    owt::cluster_manager::JoinReply reply;
    auto st = stub->Join(&ctx, req, &reply);
    if (!st.ok()) {
        errorOut = st.error_message();
        return false;
    }
    m_registeredInCluster = true;
    if (!roomId.empty()) {
        grpc::ClientContext pctx;
        owt::cluster_manager::TaskRequest treq;
        treq.set_id(m_config.workerId);
        treq.set_purpose("conference");
        treq.add_tasks(roomId);
        owt::SimpleReply srep;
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
    owt::cluster_manager::TaskRequest req;
    req.set_id(m_config.workerId);
    owt::SimpleReply rep;
    stub->KeepAlive(&ctx, req, &rep);
}

void MediaAgentBridge::unregisterConferenceWorker()
{
    auto* stub = clusterStub();
    if (!stub || !m_registeredInCluster) {
        return;
    }
    grpc::ClientContext ctx;
    owt::cluster_manager::TaskRequest req;
    req.set_id(m_config.workerId);
    owt::SimpleReply rep;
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
    owt::webrtc_agent::TransportRequest req;
    req.set_id(transportId);
    req.set_controller(controller);
    owt::SimpleReply rep;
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
    owt::IdRequest req;
    req.set_id(transportId);
    owt::SimpleReply rep;
    return stub->DestroyTransport(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::processSignaling(const std::string& endpoint,
                                        const std::string& transportId,
                                        const owt::webrtc_agent::SignalingMessage& sig,
                                        std::string& err)
{
    auto stub = webrtcStub(endpoint);
    grpc::ClientContext ctx;
    owt::webrtc_agent::SignalingRequest req;
    req.set_id(transportId);
    *req.mutable_signaling() = sig;
    owt::SimpleReply rep;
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
    owt::PublishRequest req;
    req.set_id(pubId);
    req.set_type("webrtc");
    owt::webrtc_agent::RequestOption opt;
    opt.set_transportid(transportId);
    opt.set_owner(owner);
    for (const auto& t : tracks) {
        auto* tr = opt.add_tracks();
        tr->set_mid(t.mid);
        tr->set_type(t.type);
    }
    req.mutable_option()->PackFrom(opt);
    owt::PublishReply rep;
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
    owt::UnpublishRequest req;
    req.set_id(pubId);
    owt::SimpleReply rep;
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
    owt::SubscribeRequest req;
    req.set_id(subId);
    req.set_type("webrtc");
    owt::webrtc_agent::RequestOption opt;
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
    owt::SubscribeReply rep;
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
    owt::UnsubscribeRequest req;
    req.set_id(subId);
    owt::SimpleReply rep;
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
    owt::LinkupRequest req;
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
    owt::SimpleReply rep;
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
    owt::CutoffRequest req;
    req.set_id(subId);
    owt::SimpleReply rep;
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
    owt::webrtc_agent::ControlRequest req;
    req.set_id(sessionId);
    req.set_direction(direction);
    req.set_action(action);
    for (const auto& t : tracks) {
        req.add_tracks(t);
    }
    owt::SimpleReply rep;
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
    owt::AddressReply rep;
    auto st = stub->GetInternalAddress(&ctx, owt::Empty{}, &rep);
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
                                      const std::string& roomId,
                                      const std::string& label,
                                      std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    owt::InitRequest req;
    req.set_id(roomId + "-" + label);
    req.set_type("mixing");
    req.set_domain(roomId);
    owt::audio_agent::RequestOption opt;
    opt.set_label(label);
    req.mutable_option()->PackFrom(opt);
    owt::audio_agent::InitReply rep;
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
    owt::SimpleReply rep;
    return stub->Deinit(&ctx, owt::Empty{}, &rep).ok();
}

bool MediaAgentBridge::audioAddInput(const std::string& endpoint,
                                     const std::string& streamId,
                                     const std::string& owner,
                                     const std::string& codec,
                                     std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    owt::AddInputRequest req;
    req.set_id(streamId);
    req.set_type("internal");
    req.mutable_media()->mutable_audio()->set_codec(codec.empty() ? "opus_48000_2" : codec);
    owt::audio_agent::RequestOption opt;
    opt.set_label(owner);
    req.mutable_option()->PackFrom(opt);
    owt::SimpleReply rep;
    auto st = stub->AddInput(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::audioRemoveInput(const std::string& endpoint, const std::string& streamId)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    owt::RemoveInputRequest req;
    req.set_id(streamId);
    owt::SimpleReply rep;
    return stub->RemoveInput(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::audioLinkup(const std::string& endpoint,
                                   const std::string& streamId,
                                   const InternalTrackEndpoint& audioSrc,
                                   std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    owt::LinkupRequest req;
    req.set_id(streamId);
    auto* a = req.mutable_from()->mutable_audio();
    a->set_id(audioSrc.id);
    if (!audioSrc.ip.empty()) {
        a->set_ip(audioSrc.ip);
        a->set_port(audioSrc.port);
    }
    owt::SimpleReply rep;
    auto st = stub->Linkup(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::audioCutoff(const std::string& endpoint, const std::string& streamId)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    owt::CutoffRequest req;
    req.set_id(streamId);
    owt::SimpleReply rep;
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
    owt::GenerateRequest req;
    req.set_id(forWhom);
    req.mutable_media()->mutable_audio()->mutable_format()->set_codec(
        codec.empty() ? "opus_48000_2" : codec);
    owt::GenerateReply rep;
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
    owt::DegenerateRequest req;
    req.set_id(outStreamId);
    owt::SimpleReply rep;
    return stub->Degenerate(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::audioGetInternalAddress(const std::string& endpoint,
                                               std::string& ipOut,
                                               int32_t& portOut,
                                               std::string& err)
{
    auto stub = audioStub(endpoint);
    grpc::ClientContext ctx;
    owt::AddressReply rep;
    auto st = stub->GetInternalAddress(&ctx, owt::Empty{}, &rep);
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
                                      const std::string& roomId,
                                      const std::string& label,
                                      int width,
                                      int height,
                                      int fps,
                                      std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    owt::InitRequest req;
    req.set_id(roomId + "-" + label);
    req.set_type("mixing");
    req.set_domain(roomId);
    owt::video_agent::RequestOption opt;
    opt.set_label(label);
    auto* params = opt.mutable_init()->mutable_parameters();
    params->mutable_resolution()->set_width(width);
    params->mutable_resolution()->set_height(height);
    params->set_framerate(fps);
    params->set_keyframeinterval(2);
    req.mutable_option()->PackFrom(opt);
    owt::video_agent::InitReply rep;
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
    owt::SimpleReply rep;
    return stub->Deinit(&ctx, owt::Empty{}, &rep).ok();
}

bool MediaAgentBridge::videoAddInput(const std::string& endpoint,
                                     const std::string& streamId,
                                     const std::string& codec,
                                     std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    owt::AddInputRequest req;
    req.set_id(streamId);
    req.set_type("internal");
    req.mutable_media()->mutable_video()->set_codec(codec.empty() ? "vp8" : codec);
    owt::SimpleReply rep;
    auto st = stub->AddInput(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::videoRemoveInput(const std::string& endpoint, const std::string& streamId)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    owt::RemoveInputRequest req;
    req.set_id(streamId);
    owt::SimpleReply rep;
    return stub->RemoveInput(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::videoLinkup(const std::string& endpoint,
                                   const std::string& streamId,
                                   const InternalTrackEndpoint& videoSrc,
                                   std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    owt::LinkupRequest req;
    req.set_id(streamId);
    auto* v = req.mutable_from()->mutable_video();
    v->set_id(videoSrc.id);
    if (!videoSrc.ip.empty()) {
        v->set_ip(videoSrc.ip);
        v->set_port(videoSrc.port);
    }
    owt::SimpleReply rep;
    auto st = stub->Linkup(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::videoCutoff(const std::string& endpoint, const std::string& streamId)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    owt::CutoffRequest req;
    req.set_id(streamId);
    owt::SimpleReply rep;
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
    owt::GenerateRequest req;
    auto* v = req.mutable_media()->mutable_video();
    v->mutable_format()->set_codec(codec.empty() ? "vp8" : codec);
    auto* p = v->mutable_parameters();
    p->mutable_resolution()->set_width(width);
    p->mutable_resolution()->set_height(height);
    p->set_framerate(fps);
    p->set_keyframeinterval(2);
    owt::GenerateReply rep;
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
    owt::DegenerateRequest req;
    req.set_id(outStreamId);
    owt::SimpleReply rep;
    return stub->Degenerate(&ctx, req, &rep).ok();
}

bool MediaAgentBridge::videoSetRegion(const std::string& endpoint,
                                      const std::string& streamId,
                                      const std::string& regionId,
                                      std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    owt::video_agent::RegionRequest req;
    req.set_streamid(streamId);
    req.set_regionid(regionId);
    owt::SimpleReply rep;
    auto st = stub->SetRegion(&ctx, req, &rep);
    if (!st.ok()) {
        err = st.error_message();
        return false;
    }
    return true;
}

bool MediaAgentBridge::videoSetPrimary(const std::string& endpoint,
                                       const std::string& streamId,
                                       std::string& err)
{
    auto stub = videoStub(endpoint);
    grpc::ClientContext ctx;
    owt::IdRequest req;
    req.set_id(streamId);
    owt::SimpleReply rep;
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
    owt::AddressReply rep;
    auto st = stub->GetInternalAddress(&ctx, owt::Empty{}, &rep);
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
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    if (m_stopping.load(std::memory_order_acquire) || m_listeners.count(key) > 0) {
        return;
    }
    auto listener = std::make_unique<StreamListener>();
    listener->ctx = std::make_unique<grpc::ClientContext>();
    grpc::ClientContext* rawCtx = listener->ctx.get();
    auto ch = getOrCreateChannel(endpoint);
    listener->thread = std::thread([ch, endpoint, listenerId, rawCtx, cb = std::move(cb)] {
        auto stub = owt::webrtc_agent::WebRTCAgent::NewStub(ch);
        owt::ListenRequest req;
        req.set_id(listenerId);
        auto reader = stub->ListenToNotifications(rawCtx, req);
        owt::ProgressNotification notif;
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
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    if (m_stopping.load(std::memory_order_acquire) || m_listeners.count(key) > 0) {
        return;
    }
    auto listener = std::make_unique<StreamListener>();
    listener->ctx = std::make_unique<grpc::ClientContext>();
    grpc::ClientContext* rawCtx = listener->ctx.get();
    auto ch = getOrCreateChannel(endpoint);
    listener->thread = std::thread([ch, endpoint, listenerId, rawCtx, cb = std::move(cb)] {
        auto stub = owt::audio_agent::AudioAgent::NewStub(ch);
        owt::ListenRequest req;
        req.set_id(listenerId);
        auto reader = stub->ListenToNotifications(rawCtx, req);
        owt::ProgressNotification notif;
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
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    if (m_stopping.load(std::memory_order_acquire) || m_listeners.count(key) > 0) {
        return;
    }
    auto listener = std::make_unique<StreamListener>();
    listener->ctx = std::make_unique<grpc::ClientContext>();
    grpc::ClientContext* rawCtx = listener->ctx.get();
    auto ch = getOrCreateChannel(endpoint);
    listener->thread = std::thread([ch, endpoint, listenerId, rawCtx, cb = std::move(cb)] {
        auto stub = owt::video_agent::VideoAgent::NewStub(ch);
        owt::ListenRequest req;
        req.set_id(listenerId);
        auto reader = stub->ListenToNotifications(rawCtx, req);
        owt::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (cb) {
                cb(endpoint, notif);
            }
        }
        (void)reader->Finish();
    });
    m_listeners.emplace(key, std::move(listener));
}

} // namespace owt_conference

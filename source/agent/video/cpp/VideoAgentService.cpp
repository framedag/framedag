// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "VideoAgentService.h"

#include <algorithm>
#include <chrono>

namespace framedag_video {

DEFINE_LOGGER(VideoAgentService, "framedag.VideoAgentService");

using namespace std::chrono_literals;

namespace {

class NoopClientListener final : public framedag_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

NoopClientListener& noopClientListener()
{
    static NoopClientListener inst;
    return inst;
}

} // namespace

VideoAgentService::VideoAgentService(VideoAgentConfig config)
    : m_config(std::move(config))
    , m_mixer(std::make_unique<VideoMixerEngine>())
    , m_internalServer(std::make_unique<framedag_base::InternalServer>(
          "tcp", m_config.internalMinPort, m_config.internalMaxPort, this))
{
    ELOG_INFO("VideoAgentService started (internal port=%u)",
              m_internalServer->getListeningPort());
}

VideoAgentService::~VideoAgentService()
{
    shutdown();
}

void VideoAgentService::shutdown()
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

    std::unordered_map<std::string, LinkState> links;
    std::vector<std::string> outputIds;
    {
        std::scoped_lock lock(m_mutex);
        links.swap(m_links);
        outputIds.swap(m_outputIds);
        m_mediaSubscriptions.clear();
    }

    // 1. Stop compositor thread before tearing down inputs/outputs.
    if (m_mixer) {
        m_mixer->stop();
    }
    // 2. Detach & destroy InternalClients before removing VideoInputNodes.
    for (auto& [id, link] : links) {
        (void)id;
        detachLink(link);
    }
    links.clear();
    // 3. Remove outputs from InternalServer before destroying multicasters.
    if (m_internalServer) {
        for (const auto& outId : outputIds) {
            m_internalServer->removeSource(outId);
        }
    }
    // 4. Deinit mixer.
    if (m_mixer) {
        m_mixer->deinit();
    }
    m_internalServer.reset();
}

void VideoAgentService::detachLink(LinkState& link)
{
    if (link.remoteClient && link.inputDest) {
        link.remoteClient->removeVideoDestination(link.inputDest.get());
    }
    if (link.localSource && link.inputDest) {
        link.localSource->removeVideoDestination(link.inputDest.get());
    }
    link.remoteClient.reset();
    link.localSource = nullptr;
    link.inputDest.reset();
}

void VideoAgentService::broadcastNotification(const framedag::ProgressNotification& notification)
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

void VideoAgentService::emitLayoutChange(const framedag::video_agent::VideoLayoutChangeData& data)
{
    framedag::ProgressNotification notif;
    notif.set_type("video");
    notif.set_name("onVideoLayoutChange");
    notif.mutable_data()->PackFrom(data);
    broadcastNotification(notif);
}

void VideoAgentService::onConnected(const std::string& id)
{
    ELOG_DEBUG("Internal client connected to video stream: %s", id.c_str());
}

void VideoAgentService::onDisconnected(const std::string& id)
{
    ELOG_DEBUG("Internal client disconnected from video stream: %s", id.c_str());
}

grpc::Status VideoAgentService::Init(grpc::ServerContext* /*context*/,
                                     const framedag::InitRequest* request,
                                     framedag::video_agent::InitReply* response)
{
    framedag::video_agent::RequestOption opt;
    if (request->has_option()) {
        request->option().UnpackTo(&opt);
    }

    VideoMixerInitParams params;
    params.owner = request->has_id() ? request->id() : "";
    params.label = opt.has_label() ? opt.label() : "";
    params.domain = request->has_domain() ? request->domain() : "";
    params.maxInput = m_config.maxInput;
    params.width = m_config.defaultWidth;
    params.height = m_config.defaultHeight;
    params.framerate = m_config.defaultFramerate;
    params.keyFrameInterval = m_config.defaultKeyFrameInterval;

    if (opt.has_init()) {
        const auto& initCfg = opt.init();
        if (initCfg.has_maxinput() && initCfg.maxinput() > 0) {
            params.maxInput = initCfg.maxinput();
        }
        if (initCfg.has_bgcolor()) {
            params.bgColor = {
                static_cast<uint8_t>(std::clamp(initCfg.bgcolor().r(), 0, 255)),
                static_cast<uint8_t>(std::clamp(initCfg.bgcolor().g(), 0, 255)),
                static_cast<uint8_t>(std::clamp(initCfg.bgcolor().b(), 0, 255)),
            };
        }
        if (initCfg.has_parameters()) {
            const auto& p = initCfg.parameters();
            if (p.has_resolution() && p.resolution().width() > 0 && p.resolution().height() > 0) {
                params.width = static_cast<uint32_t>(p.resolution().width());
                params.height = static_cast<uint32_t>(p.resolution().height());
            }
            if (p.framerate() > 0) {
                params.framerate = static_cast<uint32_t>(p.framerate());
            }
            if (p.keyframeinterval() > 0) {
                params.keyFrameInterval = static_cast<uint32_t>(p.keyframeinterval());
            }
        }
        if (initCfg.has_layout()) {
            const auto& l = initCfg.layout();
            if (l.has_fitpolicy()) {
                params.fitPolicy = parseFitPolicy(l.fitpolicy());
            }
            for (const auto& tpl : l.templates()) {
                std::vector<RegionSpec> regions;
                for (const auto& pr : tpl.region()) {
                    regions.push_back(VideoLayoutEngine::regionFromProto(pr));
                }
                if (!regions.empty()) {
                    params.layoutTemplates.push_back(std::move(regions));
                }
            }
        }
    }

    [[maybe_unused]] const bool initialized =
        m_mixer->init(params, [this](const framedag::video_agent::VideoLayoutChangeData& data) {
            emitLayoutChange(data);
        });

    auto* codecs = response->mutable_codecs();
    for (const auto& c : supportedVideoDecodeCodecs()) {
        codecs->add_decode(c);
    }
    for (const auto& c : supportedVideoEncodeCodecs()) {
        codecs->add_encode(c);
    }
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::Deinit(grpc::ServerContext* /*context*/,
                                       const framedag::Empty* /*request*/,
                                       framedag::SimpleReply* response)
{
    std::unordered_map<std::string, LinkState> links;
    std::vector<std::string> outputIds;
    {
        std::scoped_lock lock(m_mutex);
        links.swap(m_links);
        outputIds.swap(m_outputIds);
        m_mediaSubscriptions.clear();
    }
    m_mixer->stop();
    for (auto& [id, link] : links) {
        (void)id;
        detachLink(link);
    }
    links.clear();
    if (m_internalServer) {
        for (const auto& outId : outputIds) {
            m_internalServer->removeSource(outId);
        }
    }
    m_mixer->deinit();
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::AddInput(grpc::ServerContext* /*context*/,
                                         const framedag::AddInputRequest* request,
                                         framedag::SimpleReply* response)
{
    std::string streamId = request->has_id() && !request->id().empty()
                               ? request->id()
                               : ("video-in-" + std::to_string(m_nextId++));
    std::string codec = "vp8";
    if (request->has_media() && request->media().has_video() &&
        !request->media().video().codec().empty()) {
        codec = request->media().video().codec();
    }

    if (!m_mixer->addInput(streamId, codec)) {
        return grpc::Status(grpc::StatusCode::RESOURCE_EXHAUSTED,
                            "Failed to add video input: " + streamId);
    }
    response->set_message(streamId);
    return grpc::Status::OK;
}

void VideoAgentService::removeInputInternal(const std::string& id)
{
    LinkState link;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_links.find(id);
        if (it != m_links.end()) {
            link = std::move(it->second);
            m_links.erase(it);
        }
    }
    detachLink(link);
    m_mixer->removeInput(id);
}

grpc::Status VideoAgentService::RemoveInput(grpc::ServerContext* /*context*/,
                                            const framedag::RemoveInputRequest* request,
                                            framedag::SimpleReply* response)
{
    removeInputInternal(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::Generate(grpc::ServerContext* /*context*/,
                                         const framedag::GenerateRequest* request,
                                         framedag::GenerateReply* response)
{
    GenerateOutputParams params;
    params.codec = "vp8";
    params.width = m_config.defaultWidth;
    params.height = m_config.defaultHeight;
    params.framerate = m_config.defaultFramerate;
    params.keyFrameInterval = m_config.defaultKeyFrameInterval;

    std::string bitrateStr;
    if (request->has_media() && request->media().has_video()) {
        const auto& v = request->media().video();
        if (v.has_format() && !v.format().codec().empty()) {
            params.codec = v.format().codec();
        }
        if (v.has_parameters()) {
            const auto& p = v.parameters();
            if (p.has_resolution()) {
                if (p.resolution().width() > 0) {
                    params.width = static_cast<uint32_t>(p.resolution().width());
                }
                if (p.resolution().height() > 0) {
                    params.height = static_cast<uint32_t>(p.resolution().height());
                }
            }
            if (p.has_framerate() && p.framerate() > 0) {
                params.framerate = static_cast<uint32_t>(p.framerate());
            }
            if (p.has_keyframeinterval() && p.keyframeinterval() > 0) {
                params.keyFrameInterval = static_cast<uint32_t>(p.keyframeinterval());
            }
            if (p.has_bitrate()) {
                bitrateStr = p.bitrate();
            }
        }
    }
    params.bitrateKbps = parseBitrateKbps(bitrateStr, params.width, params.height, params.framerate);

    std::string preferredId = request->has_id() ? request->id() : "";
    auto out = m_mixer->generateOutput(params, preferredId);
    if (!out) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "Unsupported video output codec: " + params.codec);
    }

    if (auto* src = m_mixer->getOutputSource(out->streamId); src && m_internalServer) {
        m_internalServer->addSource(out->streamId, src);
    }
    {
        std::scoped_lock lock(m_mutex);
        m_outputIds.push_back(out->streamId);
    }

    response->set_id(out->streamId);
    auto* vopt = response->mutable_media()->mutable_video();
    vopt->mutable_format()->set_codec(out->resolved.codec);
    auto* rparams = vopt->mutable_parameters();
    rparams->mutable_resolution()->set_width(static_cast<int32_t>(out->resolved.width));
    rparams->mutable_resolution()->set_height(static_cast<int32_t>(out->resolved.height));
    rparams->set_framerate(static_cast<int32_t>(out->resolved.framerate));
    rparams->set_bitrate(std::to_string(out->resolved.bitrateKbps));
    rparams->set_keyframeinterval(static_cast<int32_t>(out->resolved.keyFrameInterval));
    return grpc::Status::OK;
}

void VideoAgentService::removeOutputInternal(const std::string& id)
{
    if (m_internalServer) {
        m_internalServer->removeSource(id);
    }
    {
        std::scoped_lock lock(m_mutex);
        std::erase(m_outputIds, id);
    }
    m_mixer->degenerateOutput(id);
}

grpc::Status VideoAgentService::Degenerate(grpc::ServerContext* /*context*/,
                                           const framedag::DegenerateRequest* request,
                                           framedag::SimpleReply* response)
{
    removeOutputInternal(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::SetInputActive(
    grpc::ServerContext* /*context*/,
    const framedag::video_agent::InputActiveRequest* request,
    framedag::SimpleReply* response)
{
    if (!m_mixer->setInputActive(request->id(), request->active())) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "Video input not found");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::GetRegion(grpc::ServerContext* /*context*/,
                                          const framedag::IdRequest* request,
                                          framedag::SimpleReply* response)
{
    auto region = m_mixer->getRegion(request->id());
    if (!region) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "MediaStream region not found");
    }
    response->set_message(*region);
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::SetRegion(grpc::ServerContext* /*context*/,
                                          const framedag::video_agent::RegionRequest* request,
                                          framedag::SimpleReply* response)
{
    if (!m_mixer->setRegion(request->streamid(), request->regionid())) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND,
                            "MediaStream or region not found");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::SetLayout(
    grpc::ServerContext* /*context*/,
    const framedag::video_agent::LayoutData* request,
    framedag::video_agent::VideoLayoutChangeData* response)
{
    *response = m_mixer->setLayout(*request);
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::SetPrimary(grpc::ServerContext* /*context*/,
                                           const framedag::IdRequest* request,
                                           framedag::SimpleReply* response)
{
    if (!m_mixer->setPrimary(request->id())) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "MediaStream not found");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::ForceKeyFrame(grpc::ServerContext* /*context*/,
                                              const framedag::IdRequest* request,
                                              framedag::SimpleReply* response)
{
    m_mixer->forceKeyFrame(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::ListenToNotifications(
    grpc::ServerContext* context,
    const framedag::ListenRequest* /*request*/,
    grpc::ServerWriter<framedag::ProgressNotification>* writer)
{
    auto q = std::make_shared<NotificationQueue>();
    {
        std::scoped_lock lock(m_notifyMutex);
        if (m_shuttingDown.load(std::memory_order_acquire)) {
            return grpc::Status::OK;
        }
        m_listeners.push_back(q);
    }

    while (!context->IsCancelled()) {
        framedag::ProgressNotification notif;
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

grpc::Status VideoAgentService::Publish(grpc::ServerContext* /*context*/,
                                        const framedag::PublishRequest* request,
                                        framedag::PublishReply* response)
{
    std::string streamId = request->has_id() && !request->id().empty()
                               ? request->id()
                               : ("video-pub-" + std::to_string(m_nextId++));
    std::string codec = "vp8";
    if (request->has_media() && request->media().has_video() &&
        !request->media().video().codec().empty()) {
        codec = request->media().video().codec();
    }

    if (!m_mixer->addInput(streamId, codec)) {
        return grpc::Status(grpc::StatusCode::RESOURCE_EXHAUSTED,
                            "Failed to publish video input: " + streamId);
    }
    response->set_id(streamId);
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::Unpublish(grpc::ServerContext* /*context*/,
                                          const framedag::UnpublishRequest* request,
                                          framedag::SimpleReply* response)
{
    removeInputInternal(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::Subscribe(grpc::ServerContext* /*context*/,
                                          const framedag::SubscribeRequest* request,
                                          framedag::SubscribeReply* response)
{
    std::string subId = request->has_id() && !request->id().empty()
                            ? request->id()
                            : ("video-sub-" + std::to_string(m_nextId++));
    std::string fromId;
    if (request->has_media() && request->media().has_video()) {
        fromId = request->media().video().from();
    }
    {
        std::scoped_lock lock(m_mutex);
        m_mediaSubscriptions[subId] = fromId;
    }
    response->set_id(subId);
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::Unsubscribe(grpc::ServerContext* /*context*/,
                                            const framedag::UnsubscribeRequest* request,
                                            framedag::SimpleReply* response)
{
    {
        std::scoped_lock lock(m_mutex);
        m_mediaSubscriptions.erase(request->id());
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::Linkup(grpc::ServerContext* /*context*/,
                                       const framedag::LinkupRequest* request,
                                       framedag::SimpleReply* response)
{
    const std::string& inputId = request->id();
    if (!request->has_from() || !request->from().has_video()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "Linkup request missing video source");
    }

    const auto& videoSrc = request->from().video();
    auto inputNode = m_mixer->getInput(inputId);
    if (!inputNode) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND,
                            "Video input not found for linkup: " + inputId);
    }

    LinkState oldLink;
    LinkState newLink;
    newLink.inputDest = inputNode;

    if (!videoSrc.has_ip() || videoSrc.ip().empty()) {
        framedag_base::FrameSource* localSrc = m_mixer->getOutputSource(videoSrc.id());
        if (!localSrc) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND,
                                "Local video source not found: " + videoSrc.id());
        }
        newLink.localSource = localSrc;
        localSrc->addVideoDestination(inputNode.get());
    } else {
        auto client = std::make_unique<framedag_base::InternalClient>(
            videoSrc.id(), "tcp", videoSrc.ip(),
            static_cast<unsigned int>(videoSrc.port()),
            &noopClientListener());
        client->addVideoDestination(inputNode.get());
        newLink.remoteClient = std::move(client);
    }

    {
        std::scoped_lock lock(m_mutex);
        auto it = m_links.find(inputId);
        if (it != m_links.end()) {
            oldLink = std::move(it->second);
            it->second = std::move(newLink);
        } else {
            m_links.emplace(inputId, std::move(newLink));
        }
    }
    detachLink(oldLink);

    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::Cutoff(grpc::ServerContext* /*context*/,
                                       const framedag::CutoffRequest* request,
                                       framedag::SimpleReply* response)
{
    LinkState link;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_links.find(request->id());
        if (it != m_links.end()) {
            link = std::move(it->second);
            m_links.erase(it);
        }
    }
    detachLink(link);
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status VideoAgentService::GetInternalAddress(grpc::ServerContext* /*context*/,
                                                   const framedag::Empty* /*request*/,
                                                   framedag::AddressReply* response)
{
    response->set_ip(m_config.internalIp);
    response->set_port(static_cast<int32_t>(
        m_internalServer ? m_internalServer->getListeningPort() : 0));
    return grpc::Status::OK;
}

} // namespace framedag_video

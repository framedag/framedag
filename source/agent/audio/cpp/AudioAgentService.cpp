// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "AudioAgentService.h"

#include <algorithm>
#include <chrono>

namespace framedag_audio {

DEFINE_LOGGER(AudioAgentService, "framedag.AudioAgentService");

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

AudioAgentService::AudioAgentService(AudioAgentConfig config)
    : m_config(std::move(config))
    , m_mixer(std::make_unique<AudioMixerEngine>())
    , m_internalServer(std::make_unique<framedag_base::InternalServer>(
          "tcp", m_config.internalMinPort, m_config.internalMaxPort, this))
{
    ELOG_INFO("AudioAgentService started (internal port=%u)",
              m_internalServer->getListeningPort());
}

AudioAgentService::~AudioAgentService()
{
    shutdown();
}

void AudioAgentService::shutdown()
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

    // 1. Stop mixer thread before tearing down inputs/outputs.
    if (m_mixer) {
        m_mixer->stop();
    }
    // 2. Detach and destroy InternalClients before removing input nodes.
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
    // 4. Deinit mixer (clears inputs/outputs/multicasters).
    if (m_mixer) {
        m_mixer->deinit();
    }
    m_internalServer.reset();
}

void AudioAgentService::detachLink(LinkState& link)
{
    if (link.remoteClient && link.inputDest) {
        link.remoteClient->removeAudioDestination(link.inputDest.get());
    }
    if (link.localSource && link.inputDest) {
        link.localSource->removeAudioDestination(link.inputDest.get());
    }
    link.remoteClient.reset();
    link.localSource = nullptr;
    link.inputDest.reset();
}

void AudioAgentService::broadcastNotification(const framedag::ProgressNotification& notification)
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

void AudioAgentService::emitAudioActiveness(const std::string& activeStreamId,
                                            const std::string& owner,
                                            const std::string& codec)
{
    framedag::audio_agent::AudioActivenessData data;
    data.set_activeaudioid(activeStreamId);
    if (!m_domain.empty()) {
        data.set_domain(m_domain);
    }
    auto* target = data.mutable_target();
    target->set_id(activeStreamId);
    target->set_owner(owner);
    target->set_codec(codec);
    if (!m_label.empty()) {
        target->set_label(m_label);
    }

    framedag::ProgressNotification notif;
    notif.set_type("audio");
    notif.set_name("onAudioActiveness");
    notif.mutable_data()->PackFrom(data);
    broadcastNotification(notif);
}

void AudioAgentService::onConnected(const std::string& id)
{
    ELOG_DEBUG("Internal client connected to audio stream: %s", id.c_str());
}

void AudioAgentService::onDisconnected(const std::string& id)
{
    ELOG_DEBUG("Internal client disconnected from audio stream: %s", id.c_str());
}

grpc::Status AudioAgentService::Init(grpc::ServerContext* /*context*/,
                                     const framedag::InitRequest* request,
                                     framedag::audio_agent::InitReply* response)
{
    framedag::audio_agent::RequestOption opt;
    if (request->has_option()) {
        request->option().UnpackTo(&opt);
    }
    m_domain = request->has_domain() ? request->domain() : "";
    m_label = opt.has_label() ? opt.label() : "";

    m_mixer->init(m_domain, m_label,
                  [this](const std::string& streamId,
                         const std::string& owner,
                         const std::string& codec) {
                      emitAudioActiveness(streamId, owner, codec);
                  });

    for (const auto& c : supportedAudioCodecs()) {
        response->add_codecs(c);
    }
    if (m_config.topK > 0) {
        response->set_selectingnum(m_config.topK);
    }
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::Deinit(grpc::ServerContext* /*context*/,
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

grpc::Status AudioAgentService::AddInput(grpc::ServerContext* /*context*/,
                                         const framedag::AddInputRequest* request,
                                         framedag::SimpleReply* response)
{
    std::string streamId = request->has_id() && !request->id().empty()
                               ? request->id()
                               : ("audio-in-" + std::to_string(m_nextId++));
    std::string codec = "opus_48000_2";
    if (request->has_media() && request->media().has_audio() &&
        !request->media().audio().codec().empty()) {
        codec = request->media().audio().codec();
    }

    framedag::audio_agent::RequestOption opt;
    if (request->has_option()) {
        request->option().UnpackTo(&opt);
    }
    std::string owner = opt.has_controller() ? opt.controller() : streamId;
    if (opt.has_label() && !opt.label().empty()) {
        owner = opt.label();
    }

    if (!m_mixer->addInput(streamId, owner, codec)) {
        return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to add audio input");
    }
    response->set_message(streamId);
    return grpc::Status::OK;
}

void AudioAgentService::removeInputInternal(const std::string& id)
{
    LinkState link;
    {
        std::scoped_lock lock(m_mutex);
        auto lit = m_links.find(id);
        if (lit != m_links.end()) {
            link = std::move(lit->second);
            m_links.erase(lit);
        }
    }
    detachLink(link);
    m_mixer->removeInput(id);
}

grpc::Status AudioAgentService::RemoveInput(grpc::ServerContext* /*context*/,
                                            const framedag::RemoveInputRequest* request,
                                            framedag::SimpleReply* response)
{
    removeInputInternal(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::Generate(grpc::ServerContext* /*context*/,
                                         const framedag::GenerateRequest* request,
                                         framedag::GenerateReply* response)
{
    std::string forWhom = request->has_id() ? request->id() : "";
    std::string codec = "opus_48000_2";
    if (request->has_media() && request->media().has_audio() &&
        request->media().audio().has_format() &&
        !request->media().audio().format().codec().empty()) {
        codec = request->media().audio().format().codec();
    }

    std::string outId = m_mixer->addOutput(forWhom, codec);
    if (outId.empty()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "Unsupported audio output codec: " + codec);
    }

    if (auto* src = m_mixer->getOutputSource(outId); src && m_internalServer) {
        m_internalServer->addSource(outId, src);
    }
    {
        std::scoped_lock lock(m_mutex);
        m_outputIds.push_back(outId);
    }

    response->set_id(outId);
    auto* audioOpt = response->mutable_media()->mutable_audio()->mutable_format();
    audioOpt->set_codec(codec);
    audioOpt->set_samplerate(static_cast<uint32_t>(kMixSampleRate));
    audioOpt->set_channelnum(static_cast<uint32_t>(kMixChannels));
    return grpc::Status::OK;
}

void AudioAgentService::removeOutputInternal(const std::string& id)
{
    if (m_internalServer) {
        m_internalServer->removeSource(id);
    }
    {
        std::scoped_lock lock(m_mutex);
        std::erase(m_outputIds, id);
    }
    m_mixer->removeOutput(id);
}

grpc::Status AudioAgentService::Degenerate(grpc::ServerContext* /*context*/,
                                           const framedag::DegenerateRequest* request,
                                           framedag::SimpleReply* response)
{
    removeOutputInternal(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::EnableVAD(grpc::ServerContext* /*context*/,
                                          const framedag::audio_agent::EnableVADRequest* request,
                                          framedag::SimpleReply* response)
{
    m_mixer->enableVad(request->periodms());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::ResetVAD(grpc::ServerContext* /*context*/,
                                         const framedag::Empty* /*request*/,
                                         framedag::SimpleReply* response)
{
    m_mixer->resetVad();
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::SetInputActive(
    grpc::ServerContext* /*context*/,
    const framedag::audio_agent::InputActiveRequest* request,
    framedag::SimpleReply* response)
{
    if (!m_mixer->setInputActive(request->id(), request->active())) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "Audio input not found");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::ListenToNotifications(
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

grpc::Status AudioAgentService::Publish(grpc::ServerContext* /*context*/,
                                        const framedag::PublishRequest* request,
                                        framedag::PublishReply* response)
{
    std::string streamId = request->has_id() && !request->id().empty()
                               ? request->id()
                               : ("audio-pub-" + std::to_string(m_nextId++));
    std::string codec = "opus_48000_2";
    if (request->has_media() && request->media().has_audio() &&
        !request->media().audio().codec().empty()) {
        codec = request->media().audio().codec();
    }
    framedag::audio_agent::RequestOption opt;
    if (request->has_option()) {
        request->option().UnpackTo(&opt);
    }
    std::string owner = opt.has_label() && !opt.label().empty() ? opt.label() : streamId;

    if (!m_mixer->addInput(streamId, owner, codec)) {
        return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to publish audio input");
    }
    response->set_id(streamId);
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::Unpublish(grpc::ServerContext* /*context*/,
                                          const framedag::UnpublishRequest* request,
                                          framedag::SimpleReply* response)
{
    removeInputInternal(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::Subscribe(grpc::ServerContext* /*context*/,
                                          const framedag::SubscribeRequest* request,
                                          framedag::SubscribeReply* response)
{
    std::string subId = request->has_id() && !request->id().empty()
                            ? request->id()
                            : ("audio-sub-" + std::to_string(m_nextId++));
    std::string fromId;
    if (request->has_media() && request->media().has_audio()) {
        fromId = request->media().audio().from();
    }
    {
        std::scoped_lock lock(m_mutex);
        m_mediaSubscriptions[subId] = fromId;
    }
    response->set_id(subId);
    return grpc::Status::OK;
}

grpc::Status AudioAgentService::Unsubscribe(grpc::ServerContext* /*context*/,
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

grpc::Status AudioAgentService::Linkup(grpc::ServerContext* /*context*/,
                                       const framedag::LinkupRequest* request,
                                       framedag::SimpleReply* response)
{
    const std::string& inputId = request->id();
    if (!request->has_from() || !request->from().has_audio()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "Linkup request missing audio source");
    }

    const auto& audioSrc = request->from().audio();
    auto inputNode = m_mixer->getInput(inputId);
    if (!inputNode) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND,
                            "Audio input not found for linkup: " + inputId);
    }

    LinkState oldLink;
    LinkState newLink;
    newLink.inputDest = inputNode;

    if (!audioSrc.has_ip() || audioSrc.ip().empty()) {
        framedag_base::FrameSource* localSrc = m_mixer->getOutputSource(audioSrc.id());
        if (!localSrc) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND,
                                "Local audio source not found: " + audioSrc.id());
        }
        newLink.localSource = localSrc;
        localSrc->addAudioDestination(inputNode.get());
    } else {
        auto client = std::make_unique<framedag_base::InternalClient>(
            audioSrc.id(), "tcp", audioSrc.ip(),
            static_cast<unsigned int>(audioSrc.port()),
            &noopClientListener());
        client->addAudioDestination(inputNode.get());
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

grpc::Status AudioAgentService::Cutoff(grpc::ServerContext* /*context*/,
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

grpc::Status AudioAgentService::GetInternalAddress(grpc::ServerContext* /*context*/,
                                                   const framedag::Empty* /*request*/,
                                                   framedag::AddressReply* response)
{
    response->set_ip(m_config.internalIp);
    response->set_port(static_cast<int32_t>(
        m_internalServer ? m_internalServer->getListeningPort() : 0));
    return grpc::Status::OK;
}

} // namespace framedag_audio

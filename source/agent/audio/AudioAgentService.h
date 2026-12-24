// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_AUDIO_AGENT_SERVICE_H_
#define FRAMEDAG_AUDIO_AGENT_SERVICE_H_

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>

#include <grpcpp/grpcpp.h>

#include <InternalClient.h>
#include <InternalServer.h>
#include <logger.h>

#include "AudioAgentConfig.h"
#include "AudioMixerEngine.h"
#include "audio_agent.grpc.pb.h"

namespace framedag_audio {

class AudioAgentService final : public framedag::audio_agent::AudioAgent::Service,
                                public framedag_base::InternalServer::Listener {
    DECLARE_LOGGER();

public:
    explicit AudioAgentService(AudioAgentConfig config);
    ~AudioAgentService() override;

    void shutdown();

    // All 17 RPCs from framedag.audio_agent.AudioAgent
    grpc::Status Init(grpc::ServerContext* context,
                      const framedag::InitRequest* request,
                      framedag::audio_agent::InitReply* response) override;
    grpc::Status Deinit(grpc::ServerContext* context,
                        const framedag::Empty* request,
                        framedag::SimpleReply* response) override;
    grpc::Status AddInput(grpc::ServerContext* context,
                          const framedag::AddInputRequest* request,
                          framedag::SimpleReply* response) override;
    grpc::Status RemoveInput(grpc::ServerContext* context,
                             const framedag::RemoveInputRequest* request,
                             framedag::SimpleReply* response) override;
    grpc::Status Generate(grpc::ServerContext* context,
                          const framedag::GenerateRequest* request,
                          framedag::GenerateReply* response) override;
    grpc::Status Degenerate(grpc::ServerContext* context,
                            const framedag::DegenerateRequest* request,
                            framedag::SimpleReply* response) override;
    grpc::Status EnableVAD(grpc::ServerContext* context,
                           const framedag::audio_agent::EnableVADRequest* request,
                           framedag::SimpleReply* response) override;
    grpc::Status ResetVAD(grpc::ServerContext* context,
                          const framedag::Empty* request,
                          framedag::SimpleReply* response) override;
    grpc::Status SetInputActive(grpc::ServerContext* context,
                                const framedag::audio_agent::InputActiveRequest* request,
                                framedag::SimpleReply* response) override;
    grpc::Status ListenToNotifications(
        grpc::ServerContext* context,
        const framedag::ListenRequest* request,
        grpc::ServerWriter<framedag::ProgressNotification>* writer) override;
    grpc::Status Publish(grpc::ServerContext* context,
                         const framedag::PublishRequest* request,
                         framedag::PublishReply* response) override;
    grpc::Status Unpublish(grpc::ServerContext* context,
                           const framedag::UnpublishRequest* request,
                           framedag::SimpleReply* response) override;
    grpc::Status Subscribe(grpc::ServerContext* context,
                           const framedag::SubscribeRequest* request,
                           framedag::SubscribeReply* response) override;
    grpc::Status Unsubscribe(grpc::ServerContext* context,
                             const framedag::UnsubscribeRequest* request,
                             framedag::SimpleReply* response) override;
    grpc::Status Linkup(grpc::ServerContext* context,
                        const framedag::LinkupRequest* request,
                        framedag::SimpleReply* response) override;
    grpc::Status Cutoff(grpc::ServerContext* context,
                        const framedag::CutoffRequest* request,
                        framedag::SimpleReply* response) override;
    grpc::Status GetInternalAddress(grpc::ServerContext* context,
                                    const framedag::Empty* request,
                                    framedag::AddressReply* response) override;

    // InternalServer::Listener
    void onConnected(const std::string& id) override;
    void onDisconnected(const std::string& id) override;

    [[nodiscard]] AudioMixerEngine* mixer() noexcept { return m_mixer.get(); }

private:
    struct NotificationQueue {
        std::mutex mutex;
        std::condition_variable cv;
        std::queue<framedag::ProgressNotification> items;
        bool closed = false;
    };

    struct LinkState {
        std::unique_ptr<framedag_base::InternalClient> remoteClient;
        framedag_base::FrameSource* localSource = nullptr;
        std::shared_ptr<AudioInputNode> inputDest;
    };

    void broadcastNotification(const framedag::ProgressNotification& notification);
    void emitAudioActiveness(const std::string& activeStreamId,
                             const std::string& owner,
                             const std::string& codec);
    void detachLink(LinkState& link);
    void removeInputInternal(const std::string& id);
    void removeOutputInternal(const std::string& id);

    AudioAgentConfig m_config;
    std::string m_domain;
    std::string m_label;
    std::unique_ptr<AudioMixerEngine> m_mixer;
    std::unique_ptr<framedag_base::InternalServer> m_internalServer;

    std::atomic<bool> m_shuttingDown{false};
    std::mutex m_notifyMutex;
    std::vector<std::shared_ptr<NotificationQueue>> m_listeners;

    std::mutex m_mutex;
    std::unordered_map<std::string, LinkState> m_links;
    std::unordered_map<std::string, std::string> m_mediaSubscriptions;
    std::vector<std::string> m_outputIds;
    std::atomic<uint64_t> m_nextId{1};
};

} // namespace framedag_audio

#endif // FRAMEDAG_AUDIO_AGENT_SERVICE_H_

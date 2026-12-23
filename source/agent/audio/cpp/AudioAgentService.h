// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_AUDIO_AGENT_SERVICE_H_
#define OWT_AUDIO_AGENT_SERVICE_H_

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

namespace owt_audio {

class AudioAgentService final : public owt::audio_agent::AudioAgent::Service,
                                public owt_base::InternalServer::Listener {
    DECLARE_LOGGER();

public:
    explicit AudioAgentService(AudioAgentConfig config);
    ~AudioAgentService() override;

    void shutdown();

    // All 17 RPCs from owt.audio_agent.AudioAgent
    grpc::Status Init(grpc::ServerContext* context,
                      const owt::InitRequest* request,
                      owt::audio_agent::InitReply* response) override;
    grpc::Status Deinit(grpc::ServerContext* context,
                        const owt::Empty* request,
                        owt::SimpleReply* response) override;
    grpc::Status AddInput(grpc::ServerContext* context,
                          const owt::AddInputRequest* request,
                          owt::SimpleReply* response) override;
    grpc::Status RemoveInput(grpc::ServerContext* context,
                             const owt::RemoveInputRequest* request,
                             owt::SimpleReply* response) override;
    grpc::Status Generate(grpc::ServerContext* context,
                          const owt::GenerateRequest* request,
                          owt::GenerateReply* response) override;
    grpc::Status Degenerate(grpc::ServerContext* context,
                            const owt::DegenerateRequest* request,
                            owt::SimpleReply* response) override;
    grpc::Status EnableVAD(grpc::ServerContext* context,
                           const owt::audio_agent::EnableVADRequest* request,
                           owt::SimpleReply* response) override;
    grpc::Status ResetVAD(grpc::ServerContext* context,
                          const owt::Empty* request,
                          owt::SimpleReply* response) override;
    grpc::Status SetInputActive(grpc::ServerContext* context,
                                const owt::audio_agent::InputActiveRequest* request,
                                owt::SimpleReply* response) override;
    grpc::Status ListenToNotifications(
        grpc::ServerContext* context,
        const owt::ListenRequest* request,
        grpc::ServerWriter<owt::ProgressNotification>* writer) override;
    grpc::Status Publish(grpc::ServerContext* context,
                         const owt::PublishRequest* request,
                         owt::PublishReply* response) override;
    grpc::Status Unpublish(grpc::ServerContext* context,
                           const owt::UnpublishRequest* request,
                           owt::SimpleReply* response) override;
    grpc::Status Subscribe(grpc::ServerContext* context,
                           const owt::SubscribeRequest* request,
                           owt::SubscribeReply* response) override;
    grpc::Status Unsubscribe(grpc::ServerContext* context,
                             const owt::UnsubscribeRequest* request,
                             owt::SimpleReply* response) override;
    grpc::Status Linkup(grpc::ServerContext* context,
                        const owt::LinkupRequest* request,
                        owt::SimpleReply* response) override;
    grpc::Status Cutoff(grpc::ServerContext* context,
                        const owt::CutoffRequest* request,
                        owt::SimpleReply* response) override;
    grpc::Status GetInternalAddress(grpc::ServerContext* context,
                                    const owt::Empty* request,
                                    owt::AddressReply* response) override;

    // InternalServer::Listener
    void onConnected(const std::string& id) override;
    void onDisconnected(const std::string& id) override;

    [[nodiscard]] AudioMixerEngine* mixer() noexcept { return m_mixer.get(); }

private:
    struct NotificationQueue {
        std::mutex mutex;
        std::condition_variable cv;
        std::queue<owt::ProgressNotification> items;
        bool closed = false;
    };

    struct LinkState {
        std::unique_ptr<owt_base::InternalClient> remoteClient;
        owt_base::FrameSource* localSource = nullptr;
        std::shared_ptr<AudioInputNode> inputDest;
    };

    void broadcastNotification(const owt::ProgressNotification& notification);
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
    std::unique_ptr<owt_base::InternalServer> m_internalServer;

    std::atomic<bool> m_shuttingDown{false};
    std::mutex m_notifyMutex;
    std::vector<std::shared_ptr<NotificationQueue>> m_listeners;

    std::mutex m_mutex;
    std::unordered_map<std::string, LinkState> m_links;
    std::unordered_map<std::string, std::string> m_subscriptions;
    std::vector<std::string> m_outputIds;
    std::atomic<uint64_t> m_nextId{1};
};

} // namespace owt_audio

#endif // OWT_AUDIO_AGENT_SERVICE_H_

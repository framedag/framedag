// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_VIDEO_AGENT_SERVICE_H_
#define OWT_VIDEO_AGENT_SERVICE_H_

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

#include "VideoAgentConfig.h"
#include "VideoMixerEngine.h"
#include "video_agent.grpc.pb.h"

namespace owt_video {

class VideoAgentService final : public owt::video_agent::VideoAgent::Service,
                                public owt_base::InternalServer::Listener {
    DECLARE_LOGGER();

public:
    explicit VideoAgentService(VideoAgentConfig config);
    ~VideoAgentService() override;

    void shutdown();

    // All 20 RPCs from owt.video_agent.VideoAgent
    grpc::Status Init(grpc::ServerContext* context,
                      const owt::InitRequest* request,
                      owt::video_agent::InitReply* response) override;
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
    grpc::Status SetInputActive(grpc::ServerContext* context,
                                const owt::video_agent::InputActiveRequest* request,
                                owt::SimpleReply* response) override;
    grpc::Status GetRegion(grpc::ServerContext* context,
                           const owt::IdRequest* request,
                           owt::SimpleReply* response) override;
    grpc::Status SetRegion(grpc::ServerContext* context,
                           const owt::video_agent::RegionRequest* request,
                           owt::SimpleReply* response) override;
    grpc::Status SetLayout(grpc::ServerContext* context,
                           const owt::video_agent::LayoutData* request,
                           owt::video_agent::VideoLayoutChangeData* response) override;
    grpc::Status SetPrimary(grpc::ServerContext* context,
                            const owt::IdRequest* request,
                            owt::SimpleReply* response) override;
    grpc::Status ForceKeyFrame(grpc::ServerContext* context,
                               const owt::IdRequest* request,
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

    [[nodiscard]] VideoMixerEngine* mixer() noexcept { return m_mixer.get(); }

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
        std::shared_ptr<VideoInputNode> inputDest;
    };

    void broadcastNotification(const owt::ProgressNotification& notification);
    void emitLayoutChange(const owt::video_agent::VideoLayoutChangeData& data);
    void detachLink(LinkState& link);
    void removeInputInternal(const std::string& id);
    void removeOutputInternal(const std::string& id);

    VideoAgentConfig m_config;
    std::unique_ptr<VideoMixerEngine> m_mixer;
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

} // namespace owt_video

#endif // OWT_VIDEO_AGENT_SERVICE_H_

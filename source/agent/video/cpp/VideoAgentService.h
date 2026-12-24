// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_VIDEO_AGENT_SERVICE_H_
#define FRAMEDAG_VIDEO_AGENT_SERVICE_H_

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

namespace framedag_video {

class VideoAgentService final : public framedag::video_agent::VideoAgent::Service,
                                public framedag_base::InternalServer::Listener {
    DECLARE_LOGGER();

public:
    explicit VideoAgentService(VideoAgentConfig config);
    ~VideoAgentService() override;

    void shutdown();

    // All 20 RPCs from framedag.video_agent.VideoAgent
    grpc::Status Init(grpc::ServerContext* context,
                      const framedag::InitRequest* request,
                      framedag::video_agent::InitReply* response) override;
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
    grpc::Status SetInputActive(grpc::ServerContext* context,
                                const framedag::video_agent::InputActiveRequest* request,
                                framedag::SimpleReply* response) override;
    grpc::Status GetRegion(grpc::ServerContext* context,
                           const framedag::IdRequest* request,
                           framedag::SimpleReply* response) override;
    grpc::Status SetRegion(grpc::ServerContext* context,
                           const framedag::video_agent::RegionRequest* request,
                           framedag::SimpleReply* response) override;
    grpc::Status SetLayout(grpc::ServerContext* context,
                           const framedag::video_agent::LayoutData* request,
                           framedag::video_agent::VideoLayoutChangeData* response) override;
    grpc::Status SetPrimary(grpc::ServerContext* context,
                            const framedag::IdRequest* request,
                            framedag::SimpleReply* response) override;
    grpc::Status ForceKeyFrame(grpc::ServerContext* context,
                               const framedag::IdRequest* request,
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

    [[nodiscard]] VideoMixerEngine* mixer() noexcept { return m_mixer.get(); }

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
        std::shared_ptr<VideoInputNode> inputDest;
    };

    void broadcastNotification(const framedag::ProgressNotification& notification);
    void emitLayoutChange(const framedag::video_agent::VideoLayoutChangeData& data);
    void detachLink(LinkState& link);
    void removeInputInternal(const std::string& id);
    void removeOutputInternal(const std::string& id);

    VideoAgentConfig m_config;
    std::unique_ptr<VideoMixerEngine> m_mixer;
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

} // namespace framedag_video

#endif // FRAMEDAG_VIDEO_AGENT_SERVICE_H_

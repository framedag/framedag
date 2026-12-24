// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_WEBRTC_AGENT_SERVICE_H_
#define FRAMEDAG_WEBRTC_AGENT_SERVICE_H_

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

#include "WebRtcAgentConfig.h"
#include "WebRtcTransport.h"
#include "webrtc_agent.grpc.pb.h"

namespace framedag_webrtc {

class WebRtcAgentService final : public framedag::webrtc_agent::WebRTCAgent::Service,
                                 public framedag_base::InternalServer::Listener {
    DECLARE_LOGGER();

public:
    explicit WebRtcAgentService(WebRtcAgentConfig config);
    ~WebRtcAgentService() override;

    WebRtcAgentService(const WebRtcAgentService&) = delete;
    WebRtcAgentService& operator=(const WebRtcAgentService&) = delete;
    WebRtcAgentService(WebRtcAgentService&&) = delete;
    WebRtcAgentService& operator=(WebRtcAgentService&&) = delete;

    void shutdown();

    // gRPC RPCs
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
    grpc::Status ListenToNotifications(
        grpc::ServerContext* context,
        const framedag::ListenRequest* request,
        grpc::ServerWriter<framedag::ProgressNotification>* writer) override;
    grpc::Status GetInternalAddress(grpc::ServerContext* context,
                                    const framedag::Empty* request,
                                    framedag::AddressReply* response) override;
    grpc::Status ProcessSignaling(grpc::ServerContext* context,
                                  const framedag::webrtc_agent::SignalingRequest* request,
                                  framedag::SimpleReply* response) override;
    grpc::Status CreateTransport(grpc::ServerContext* context,
                                 const framedag::webrtc_agent::TransportRequest* request,
                                 framedag::SimpleReply* response) override;
    grpc::Status DestroyTransport(grpc::ServerContext* context,
                                  const framedag::IdRequest* request,
                                  framedag::SimpleReply* response) override;
    grpc::Status SessionControl(grpc::ServerContext* context,
                                const framedag::webrtc_agent::ControlRequest* request,
                                framedag::SimpleReply* response) override;

    // InternalServer::Listener
    void onConnected(const std::string& id) override;
    void onDisconnected(const std::string& id) override;

private:
    struct NotificationQueue {
        std::mutex mutex;
        std::condition_variable cv;
        std::queue<framedag::ProgressNotification> items;
        bool closed = false;
    };

    struct TrackBinding {
        std::string id;
        std::string transportId;
        std::string mid;
        std::string owner;
        bool isPublication = false;
        framedag_base::FrameSource* localSource = nullptr;
        framedag_base::FrameDestination* localDest = nullptr;
    };

    struct PendingLink {
        std::string id;
        std::string ip;
        int32_t port = 0;
        bool isVideo = false;
    };

    struct LinkState {
        std::vector<std::pair<framedag_base::FrameSource*, framedag_base::FrameDestination*>> localLinks;
        std::vector<std::unique_ptr<framedag_base::InternalClient>> remoteClients;
        std::vector<PendingLink> pending;
    };

    void broadcastNotification(const framedag::ProgressNotification& notification);
    void emitTransportProgress(const std::string& transportId,
                               const framedag::webrtc_agent::SignalingMessage& sig);
    void emitTrackUpdate(const std::string& transportId,
                         const framedag::webrtc_agent::TrackUpdateData& data);
    void emitMediaUpdate(const std::string& trackId, int width, int height, const std::string& codec);
    void cleanupLink(LinkState& link, framedag_base::FrameDestination* dest);
    void mountLink(const std::string& subId,
                   framedag_base::FrameDestination* dest,
                   const PendingLink& pendingLink);
    void rebindTransportBindings(const std::string& transportId);
    void drainPendingLinks();

    WebRtcAgentConfig m_config;
    std::shared_ptr<DtlsCertificate> m_cert;
    std::unique_ptr<framedag_base::InternalServer> m_internalServer;

    std::atomic<bool> m_shuttingDown{false};
    std::mutex m_notifyMutex;
    std::vector<std::shared_ptr<NotificationQueue>> m_listeners;

    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<WebRtcTransport>> m_transports;
    std::unordered_map<std::string, TrackBinding> m_publications;
    std::unordered_map<std::string, TrackBinding> m_mediaSubscriptions;
    std::unordered_map<std::string, LinkState> m_links;
};

} // namespace framedag_webrtc

#endif // FRAMEDAG_WEBRTC_AGENT_SERVICE_H_

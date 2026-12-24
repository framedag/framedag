// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_MEDIA_HUB_SERVICE_H_
#define FRAMEDAG_MEDIA_HUB_SERVICE_H_

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <grpcpp/grpcpp.h>

#include <logger.h>

#include "CascadeBridge.h"
#include "MediaHubConfig.h"
#include "MediaAgentBridge.h"
#include "media_hub.grpc.pb.h"

namespace framedag_media_hub {

class MediaHubService final : public framedag::media_hub::MediaHub::Service {
    DECLARE_LOGGER();

public:
    explicit MediaHubService(MediaHubConfig config);
    ~MediaHubService() override;

    void shutdown();

    // Core MediaHub RPCs
    grpc::Status AttachEndpoint(grpc::ServerContext* context,
                      const framedag::media_hub::AttachEndpointRequest* request,
                      framedag::media_hub::AttachEndpointReply* response) override;
    grpc::Status DetachEndpoint(grpc::ServerContext* context,
                       const framedag::IdRequest* request,
                       framedag::SimpleReply* response) override;
    grpc::Status Text(grpc::ServerContext* context,
                      const framedag::media_hub::TextRequest* request,
                      framedag::SimpleReply* response) override;
    grpc::Status Publish(grpc::ServerContext* context,
                         const framedag::media_hub::MediaSessionPublish* request,
                         framedag::SimpleReply* response) override;
    grpc::Status Unpublish(grpc::ServerContext* context,
                           const framedag::media_hub::EndRequest* request,
                           framedag::SimpleReply* response) override;
    grpc::Status Subscribe(grpc::ServerContext* context,
                           const framedag::media_hub::MediaSessionSubscribe* request,
                           framedag::SimpleReply* response) override;
    grpc::Status Unsubscribe(grpc::ServerContext* context,
                             const framedag::media_hub::EndRequest* request,
                             framedag::SimpleReply* response) override;
    grpc::Status MediaStreamControl(grpc::ServerContext* context,
                               const framedag::media_hub::ControlRequest* request,
                               framedag::SimpleReply* response) override;
    grpc::Status MediaSubscriptionControl(grpc::ServerContext* context,
                                     const framedag::media_hub::ControlRequest* request,
                                     framedag::SimpleReply* response) override;
    grpc::Status DestroyMediaSession(grpc::ServerContext* context,
                         const framedag::Empty* request,
                         framedag::SimpleReply* response) override;

    // OAM RPCs
    grpc::Status GetEndpoints(grpc::ServerContext* context,
                                 const framedag::Empty* request,
                                 framedag::media_hub::EndpointsReply* response) override;
    grpc::Status ControlEndpoint(
        grpc::ServerContext* context,
        const framedag::media_hub::UpdateEndpointRequest* request,
        framedag::media_hub::Endpoint* response) override;
    grpc::Status DropEndpoint(grpc::ServerContext* context,
                                 const framedag::IdRequest* request,
                                 framedag::media_hub::Endpoint* response) override;
    grpc::Status GetMediaStreams(grpc::ServerContext* context,
                            const framedag::Empty* request,
                            framedag::media_hub::MediaStreamsReply* response) override;
    grpc::Status GetMediaStreamInfo(grpc::ServerContext* context,
                               const framedag::IdRequest* request,
                               framedag::media_hub::MediaStream* response) override;
    grpc::Status ControlMediaStream(grpc::ServerContext* context,
                               const framedag::media_hub::ManageControlRequest* request,
                               framedag::media_hub::MediaStream* response) override;
    grpc::Status DeleteMediaStream(grpc::ServerContext* context,
                              const framedag::IdRequest* request,
                              framedag::SimpleReply* response) override;
    grpc::Status GetMediaSubscriptions(grpc::ServerContext* context,
                                  const framedag::media_hub::TypeRequest* request,
                                  framedag::media_hub::MediaSubscriptionsReply* response) override;
    grpc::Status GetMediaSubscriptionInfo(grpc::ServerContext* context,
                                     const framedag::IdRequest* request,
                                     framedag::media_hub::MediaSubscription* response) override;
    grpc::Status ControlMediaSubscription(
        grpc::ServerContext* context,
        const framedag::media_hub::ManageControlRequest* request,
        framedag::media_hub::MediaSubscription* response) override;
    grpc::Status DeleteMediaSubscription(grpc::ServerContext* context,
                                    const framedag::media_hub::TypeRequest* request,
                                    framedag::SimpleReply* response) override;

    // Signaling & notifications
    grpc::Status OnSessionSignaling(grpc::ServerContext* context,
                                    const framedag::media_hub::SignalingRequest* request,
                                    framedag::SimpleReply* response) override;
    grpc::Status ListenToNotifications(
        grpc::ServerContext* context,
        const framedag::IdRequest* request,
        grpc::ServerWriter<framedag::media_hub::SignalingNotification>* writer) override;

    // Excluded edge RPCs (return UNIMPLEMENTED)
    grpc::Status AddMediaStreamingIn(grpc::ServerContext* context,
                                const framedag::media_hub::MediaStreamingInRequest* request,
                                framedag::media_hub::MediaStream* response) override;
    grpc::Status AddServerSideMediaSubscription(
        grpc::ServerContext* context,
        const framedag::media_hub::ServerMediaSubscriptionRequest* request,
        framedag::media_hub::MediaSubscription* response) override;
    grpc::Status GetSipCalls(grpc::ServerContext* context,
                             const framedag::Empty* request,
                             framedag::media_hub::SipCallsReply* response) override;
    grpc::Status GetSipCall(grpc::ServerContext* context,
                            const framedag::IdRequest* request,
                            framedag::media_hub::SipCall* response) override;
    grpc::Status makeSipCall(grpc::ServerContext* context,
                             const framedag::media_hub::MakeSipCallRequest* request,
                             framedag::media_hub::SipCall* response) override;
    grpc::Status controlSipCall(grpc::ServerContext* context,
                                const framedag::media_hub::ManageControlRequest* request,
                                framedag::media_hub::SipCall* response) override;
    grpc::Status endSipCall(grpc::ServerContext* context,
                            const framedag::IdRequest* request,
                            framedag::SimpleReply* response) override;
    grpc::Status ValidateWebTransportToken(grpc::ServerContext* context,
                                           const framedag::media_hub::TokenInfo* request,
                                           framedag::media_hub::TokenInfo* response) override;
    grpc::Status PostWebTransportTokenResult(grpc::ServerContext* context,
                                             const framedag::media_hub::TokenInfo* request,
                                             framedag::SimpleReply* response) override;

    // Cross-cluster cascading RPCs
    grpc::Status GetMediaStreamInternalAddress(grpc::ServerContext* context,
                                          const framedag::IdRequest* request,
                                          framedag::AddressReply* response) override;
    grpc::Status StartCascade(grpc::ServerContext* context,
                              const framedag::media_hub::CascadeRequest* request,
                              framedag::media_hub::CascadeInfo* response) override;
    grpc::Status StopCascade(grpc::ServerContext* context,
                             const framedag::IdRequest* request,
                             framedag::SimpleReply* response) override;
    grpc::Status GetCascades(grpc::ServerContext* context,
                             const framedag::Empty* request,
                             framedag::media_hub::CascadesReply* response) override;

    bool registerWithCluster(const std::string& sessionId, std::string& errorOut);
    [[nodiscard]] CascadeBridge* cascadeBridge() noexcept { return m_cascadeBridge.get(); }
    void registerExternalMediaStreamForCascade(const std::string& mediaStreamId,
                                          const std::string& internalIp,
                                          int32_t internalPort,
                                          bool hasAudio = true,
                                          bool hasVideo = true);

private:
    struct NotificationQueue {
        std::string listenerId;
        std::mutex mutex;
        std::condition_variable cv;
        std::queue<framedag::media_hub::SignalingNotification> items;
        bool closed = false;
    };

    struct MediaStreamEntry {
        framedag::media_hub::MediaStream proto;
        std::string ownerId;
        std::string transportId;
        std::string webrtcEndpoint;
        std::string internalIp;
        int32_t internalPort = 0;
        bool isMixed = false;
        std::string viewLabel;
        std::unordered_set<std::string> inViews;
        std::string streamingEndpoint;
        std::string streamingInId;
        std::string cascadeId;
    };

    struct MediaSubscriptionEntry {
        framedag::media_hub::MediaSubscription proto;
        std::string endpointId;
        std::string transportId;
        std::string webrtcEndpoint;
        std::string audioFrom;
        std::string videoFrom;
        std::string audioGenId;
        std::string videoGenId;
        std::string audioEndpoint;
        std::string videoEndpoint;
        std::string serverSubType; // "recording" | "streaming" | "analytics" | "platform"
        std::string serverSubEndpoint;
    };

    struct CascadeEntry {
        framedag::media_hub::CascadeInfo proto;
        std::string localMediaStreamId;
    };

    struct MixViewState {
        std::string label;
        std::string mediaStreamId;
        std::string audioEndpoint;
        std::string audioInternalIp;
        int32_t audioInternalPort = 0;
        std::string videoEndpoint;
        std::string videoInternalIp;
        int32_t videoInternalPort = 0;
        std::unordered_set<std::string> inputStreams;
    };

    void ensureMediaSessionInitialized(const std::string& sessionId);
    void sendNotificationTo(const std::string& targetId,
                            const framedag::media_hub::SignalingNotification& notif);
    void broadcastNotification(const framedag::media_hub::SignalingNotification& notif,
                               const std::string& excludeId = "");
    void handleMediaProgress(const std::string& endpoint,
                             const framedag::ProgressNotification& notif);
    void cleanupMediaStream(const std::string& mediaStreamId);
    void cleanupMediaSubscription(const std::string& subId);
    void cleanupEndpoint(const std::string& endpointId, const std::string& action);
    void addMediaStreamToView(const std::string& mediaStreamId, const std::string& viewLabel);
    void removeMediaStreamFromView(const std::string& mediaStreamId, const std::string& viewLabel);
    void applyMediaStreamCommand(MediaStreamEntry& stream, const std::string& commandJson);
    void applyMediaSubscriptionCommand(MediaSubscriptionEntry& sub, const std::string& commandJson);
    void destroyMediaSessionState();
    bool resolveMediaStreamInternalSourceLocked(const std::string& mediaStreamId,
                                           bool isVideo,
                                           std::string& idOut,
                                           std::string& ipOut,
                                           int32_t& portOut) const;

    MediaHubConfig m_config;
    std::unique_ptr<MediaAgentBridge> m_bridge;
    std::unique_ptr<CascadeBridge> m_cascadeBridge;

    std::atomic<bool> m_shuttingDown{false};
    std::atomic<uint64_t> m_extIdCounter{1};
    std::mutex m_notifyMutex;
    std::vector<std::shared_ptr<NotificationQueue>> m_listeners;

    std::mutex m_mutex;
    bool m_initialized = false;
    std::string m_sessionId;
    std::unordered_map<std::string, framedag::media_hub::Endpoint> m_endpoints;
    std::unordered_map<std::string, MediaStreamEntry> m_mediaStreams;
    std::unordered_map<std::string, MediaSubscriptionEntry> m_mediaSubscriptions;
    std::unordered_map<std::string, CascadeEntry> m_cascades;
    std::unordered_map<std::string, std::string> m_sipCallEndpoints;
    std::unordered_map<std::string, std::string> m_transportToAgentEndpoint;
    std::unordered_map<std::string, std::string> m_transportToEndpointId;
    std::unordered_map<std::string, MixViewState> m_views;
    std::unordered_map<std::string, std::string> m_mediaStreamToView;
};

} // namespace framedag_media_hub

#endif // FRAMEDAG_MEDIA_HUB_SERVICE_H_

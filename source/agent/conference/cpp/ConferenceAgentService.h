// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_CONFERENCE_AGENT_SERVICE_H_
#define OWT_CONFERENCE_AGENT_SERVICE_H_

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
#include "ConferenceAgentConfig.h"
#include "MediaAgentBridge.h"
#include "conference_agent.grpc.pb.h"

namespace owt_conference {

class ConferenceAgentService final : public owt::conference_agent::ConferenceAgent::Service {
    DECLARE_LOGGER();

public:
    explicit ConferenceAgentService(ConferenceAgentConfig config);
    ~ConferenceAgentService() override;

    void shutdown();

    // Core conference RPCs
    grpc::Status Join(grpc::ServerContext* context,
                      const owt::conference_agent::JoinRequest* request,
                      owt::conference_agent::JoinReply* response) override;
    grpc::Status Leave(grpc::ServerContext* context,
                       const owt::IdRequest* request,
                       owt::SimpleReply* response) override;
    grpc::Status Text(grpc::ServerContext* context,
                      const owt::conference_agent::TextRequest* request,
                      owt::SimpleReply* response) override;
    grpc::Status Publish(grpc::ServerContext* context,
                         const owt::conference_agent::RoomPublish* request,
                         owt::SimpleReply* response) override;
    grpc::Status Unpublish(grpc::ServerContext* context,
                           const owt::conference_agent::EndRequest* request,
                           owt::SimpleReply* response) override;
    grpc::Status Subscribe(grpc::ServerContext* context,
                           const owt::conference_agent::RoomSubscribe* request,
                           owt::SimpleReply* response) override;
    grpc::Status Unsubscribe(grpc::ServerContext* context,
                             const owt::conference_agent::EndRequest* request,
                             owt::SimpleReply* response) override;
    grpc::Status StreamControl(grpc::ServerContext* context,
                               const owt::conference_agent::ControlRequest* request,
                               owt::SimpleReply* response) override;
    grpc::Status SubscriptionControl(grpc::ServerContext* context,
                                     const owt::conference_agent::ControlRequest* request,
                                     owt::SimpleReply* response) override;
    grpc::Status Destroy(grpc::ServerContext* context,
                         const owt::Empty* request,
                         owt::SimpleReply* response) override;

    // OAM RPCs
    grpc::Status GetParticipants(grpc::ServerContext* context,
                                 const owt::Empty* request,
                                 owt::conference_agent::ParticipantsReply* response) override;
    grpc::Status ControlParticipant(
        grpc::ServerContext* context,
        const owt::conference_agent::UpdateParticipantRequest* request,
        owt::conference_agent::Participant* response) override;
    grpc::Status DropParticipant(grpc::ServerContext* context,
                                 const owt::IdRequest* request,
                                 owt::conference_agent::Participant* response) override;
    grpc::Status GetStreams(grpc::ServerContext* context,
                            const owt::Empty* request,
                            owt::conference_agent::StreamsReply* response) override;
    grpc::Status GetStreamInfo(grpc::ServerContext* context,
                               const owt::IdRequest* request,
                               owt::conference_agent::Stream* response) override;
    grpc::Status ControlStream(grpc::ServerContext* context,
                               const owt::conference_agent::ManageControlRequest* request,
                               owt::conference_agent::Stream* response) override;
    grpc::Status DeleteStream(grpc::ServerContext* context,
                              const owt::IdRequest* request,
                              owt::SimpleReply* response) override;
    grpc::Status GetSubscriptions(grpc::ServerContext* context,
                                  const owt::conference_agent::TypeRequest* request,
                                  owt::conference_agent::SubscriptionsReply* response) override;
    grpc::Status GetSubscriptionInfo(grpc::ServerContext* context,
                                     const owt::IdRequest* request,
                                     owt::conference_agent::Subscription* response) override;
    grpc::Status ControlSubscription(
        grpc::ServerContext* context,
        const owt::conference_agent::ManageControlRequest* request,
        owt::conference_agent::Subscription* response) override;
    grpc::Status DeleteSubscription(grpc::ServerContext* context,
                                    const owt::conference_agent::TypeRequest* request,
                                    owt::conference_agent::JoinReply* response) override;

    // Signaling & notifications
    grpc::Status OnSessionSignaling(grpc::ServerContext* context,
                                    const owt::conference_agent::SignalingRequest* request,
                                    owt::SimpleReply* response) override;
    grpc::Status ListenToNotifications(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        grpc::ServerWriter<owt::conference_agent::SignalingNotification>* writer) override;

    // Excluded edge RPCs (return UNIMPLEMENTED)
    grpc::Status AddStreamingIn(grpc::ServerContext* context,
                                const owt::conference_agent::StreamingInRequest* request,
                                owt::conference_agent::Stream* response) override;
    grpc::Status AddServerSideSubscription(
        grpc::ServerContext* context,
        const owt::conference_agent::ServerSubRequest* request,
        owt::conference_agent::Subscription* response) override;
    grpc::Status GetSipCalls(grpc::ServerContext* context,
                             const owt::Empty* request,
                             owt::conference_agent::SipCallsReply* response) override;
    grpc::Status GetSipCall(grpc::ServerContext* context,
                            const owt::IdRequest* request,
                            owt::conference_agent::SipCall* response) override;
    grpc::Status makeSipCall(grpc::ServerContext* context,
                             const owt::conference_agent::MakeSipCallRequest* request,
                             owt::conference_agent::SipCall* response) override;
    grpc::Status controlSipCall(grpc::ServerContext* context,
                                const owt::conference_agent::ManageControlRequest* request,
                                owt::conference_agent::SipCall* response) override;
    grpc::Status endSipCall(grpc::ServerContext* context,
                            const owt::IdRequest* request,
                            owt::SimpleReply* response) override;
    grpc::Status ValidateWebTransportToken(grpc::ServerContext* context,
                                           const owt::conference_agent::TokenInfo* request,
                                           owt::conference_agent::TokenInfo* response) override;
    grpc::Status PostWebTransportTokenResult(grpc::ServerContext* context,
                                             const owt::conference_agent::TokenInfo* request,
                                             owt::SimpleReply* response) override;

    // Cross-cluster cascading RPCs
    grpc::Status GetStreamInternalAddress(grpc::ServerContext* context,
                                          const owt::IdRequest* request,
                                          owt::AddressReply* response) override;
    grpc::Status StartCascade(grpc::ServerContext* context,
                              const owt::conference_agent::CascadeRequest* request,
                              owt::conference_agent::CascadeInfo* response) override;
    grpc::Status StopCascade(grpc::ServerContext* context,
                             const owt::IdRequest* request,
                             owt::SimpleReply* response) override;
    grpc::Status GetCascades(grpc::ServerContext* context,
                             const owt::Empty* request,
                             owt::conference_agent::CascadesReply* response) override;

    bool registerWithCluster(const std::string& roomId, std::string& errorOut);
    [[nodiscard]] CascadeBridge* cascadeBridge() noexcept { return m_cascadeBridge.get(); }
    void registerExternalStreamForCascade(const std::string& streamId,
                                          const std::string& internalIp,
                                          int32_t internalPort,
                                          bool hasAudio = true,
                                          bool hasVideo = true);

private:
    struct NotificationQueue {
        std::string listenerId;
        std::mutex mutex;
        std::condition_variable cv;
        std::queue<owt::conference_agent::SignalingNotification> items;
        bool closed = false;
    };

    struct StreamEntry {
        owt::conference_agent::Stream proto;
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

    struct SubscriptionEntry {
        owt::conference_agent::Subscription proto;
        std::string participantId;
        std::string transportId;
        std::string webrtcEndpoint;
        std::string audioFrom;
        std::string videoFrom;
        std::string audioGenId;
        std::string videoGenId;
        std::string audioEndpoint;
        std::string videoEndpoint;
        std::string serverSubType; // "recording" | "streaming" | "analytics"
        std::string serverSubEndpoint;
    };

    struct CascadeEntry {
        owt::conference_agent::CascadeInfo proto;
        std::string localStreamId;
    };

    struct MixViewState {
        std::string label;
        std::string streamId;
        std::string audioEndpoint;
        std::string audioInternalIp;
        int32_t audioInternalPort = 0;
        std::string videoEndpoint;
        std::string videoInternalIp;
        int32_t videoInternalPort = 0;
        std::unordered_set<std::string> inputStreams;
    };

    void ensureRoomInitialized(const std::string& roomId);
    void sendNotificationTo(const std::string& targetId,
                            const owt::conference_agent::SignalingNotification& notif);
    void broadcastNotification(const owt::conference_agent::SignalingNotification& notif,
                               const std::string& excludeId = "");
    void handleMediaProgress(const std::string& endpoint,
                             const owt::ProgressNotification& notif);
    void cleanupStream(const std::string& streamId);
    void cleanupSubscription(const std::string& subId);
    void cleanupParticipant(const std::string& participantId, const std::string& action);
    void addStreamToView(const std::string& streamId, const std::string& viewLabel);
    void removeStreamFromView(const std::string& streamId, const std::string& viewLabel);
    void applyStreamCommand(StreamEntry& stream, const std::string& commandJson);
    void applySubscriptionCommand(SubscriptionEntry& sub, const std::string& commandJson);
    void destroyRoomState();
    bool resolveStreamInternalSourceLocked(const std::string& streamId,
                                           bool isVideo,
                                           std::string& idOut,
                                           std::string& ipOut,
                                           int32_t& portOut) const;

    ConferenceAgentConfig m_config;
    std::unique_ptr<MediaAgentBridge> m_bridge;
    std::unique_ptr<CascadeBridge> m_cascadeBridge;

    std::atomic<bool> m_shuttingDown{false};
    std::atomic<uint64_t> m_extIdCounter{1};
    std::mutex m_notifyMutex;
    std::vector<std::shared_ptr<NotificationQueue>> m_listeners;

    std::mutex m_mutex;
    bool m_initialized = false;
    std::string m_roomId;
    std::unordered_map<std::string, owt::conference_agent::Participant> m_participants;
    std::unordered_map<std::string, StreamEntry> m_streams;
    std::unordered_map<std::string, SubscriptionEntry> m_subscriptions;
    std::unordered_map<std::string, CascadeEntry> m_cascades;
    std::unordered_map<std::string, std::string> m_sipCallEndpoints;
    std::unordered_map<std::string, std::string> m_transportToEndpoint;
    std::unordered_map<std::string, std::string> m_transportToParticipant;
    std::unordered_map<std::string, MixViewState> m_views;
    std::unordered_map<std::string, std::string> m_streamToView;
};

} // namespace owt_conference

#endif // OWT_CONFERENCE_AGENT_SERVICE_H_

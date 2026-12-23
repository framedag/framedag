// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_PORTAL_SERVER_H_
#define FRAMEDAG_PORTAL_SERVER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <grpcpp/grpcpp.h>

#include <ClusterWorkerClient.h>
#include <JwksClient.h>
#include <logger.h>

#include "PortalConfig.h"
#include "cluster_manager.grpc.pb.h"
#include "conference_agent.grpc.pb.h"

namespace framedag_portal {

class WhipWhepHandler;

class PortalServer {
    DECLARE_LOGGER();
    friend class WhipWhepHandler;

public:
    explicit PortalServer(PortalConfig config);
    ~PortalServer();

    PortalServer(const PortalServer&) = delete;
    PortalServer& operator=(const PortalServer&) = delete;
    PortalServer(PortalServer&&) = delete;
    PortalServer& operator=(PortalServer&&) = delete;

    bool start();
    void stop();

    [[nodiscard]] uint16_t listeningPort() const noexcept { return m_listeningPort.load(std::memory_order_acquire); }
    [[nodiscard]] bool isTlsEnabled() const noexcept
    {
        return m_tlsEnabled.load(std::memory_order_acquire);
    }

    bool registerWithCluster(std::string& errorOut);
    void unregisterFromCluster();

private:
    struct TicketSessionRecord {
        std::string roomId;
        std::string user;
        std::string role;
        std::string confEndpoint;
        int64_t expiresAtMs = 0;
    };

    class WsSession;
    struct Impl;

    std::string nextParticipantId();
    std::string nextSessionId(const std::string& prefix);

    std::shared_ptr<grpc::Channel> getOrCreateChannel(const std::string& endpoint);
    framedag::cluster_manager::ClusterManager::Stub* clusterStub();
    std::unique_ptr<framedag::conference_agent::ConferenceAgent::Stub> conferenceStub(
        const std::string& endpoint);
    std::string resolveConferenceEndpoint(const std::string& roomId, std::string& errorOut);

    bool verifyToken(const std::string& base64Token,
                     std::string& roomIdOut,
                     std::string& userOut,
                     std::string& roleOut,
                     std::string& errorOut);
    std::string makeReconnectionTicket(const std::string& participantId);
    bool verifyReconnectionTicket(const std::string& base64Ticket,
                                  std::string& participantIdOut,
                                  std::string& errorOut);
    void saveTicketSession(const std::string& participantId,
                           const std::string& roomId,
                           const std::string& user,
                           const std::string& role,
                           const std::string& confEndpoint);
    std::optional<TicketSessionRecord> lookupTicketSession(const std::string& participantId);

    void registerSession(const std::shared_ptr<WsSession>& session);
    void cleanupClosedSessions();

    PortalConfig m_config;
    std::unique_ptr<Impl> m_impl;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_tlsEnabled{false};
    std::atomic<uint16_t> m_listeningPort{0};
    std::atomic<uint64_t> m_idCounter{1};

    std::mutex m_grpcMutex;
    std::unordered_map<std::string, std::shared_ptr<grpc::Channel>> m_channels;
    std::unique_ptr<framedag::cluster_manager::ClusterManager::Stub> m_clusterStub;
    std::unique_ptr<framedag_cluster::ClusterWorkerClient> m_workerClient;

    std::mutex m_ticketMutex;
    std::unordered_map<std::string, TicketSessionRecord> m_ticketSessions;

    std::mutex m_sessionMutex;
    std::vector<std::weak_ptr<WsSession>> m_sessions;
    std::unique_ptr<WhipWhepHandler> m_whipWhep;
    std::unique_ptr<framedag_auth::JwksClient> m_jwksClient;
};

} // namespace framedag_portal

#endif // FRAMEDAG_PORTAL_SERVER_H_

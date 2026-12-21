// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_PORTAL_SERVER_H_
#define OWT_PORTAL_SERVER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <grpcpp/grpcpp.h>

#include <logger.h>

#include "PortalConfig.h"
#include "cluster_manager.grpc.pb.h"
#include "conference_agent.grpc.pb.h"

namespace owt_portal {

class PortalServer {
    DECLARE_LOGGER();

public:
    explicit PortalServer(PortalConfig config);
    ~PortalServer();

    PortalServer(const PortalServer&) = delete;
    PortalServer& operator=(const PortalServer&) = delete;

    bool start();
    void stop();

    uint16_t listeningPort() const { return m_listeningPort.load(std::memory_order_acquire); }

    bool registerWithCluster(std::string& errorOut);
    void unregisterFromCluster();

private:
    class HttpUpgradeSession;
    class WsSession;

    void doAccept();
    std::string nextParticipantId();
    std::string nextSessionId(const std::string& prefix);

    std::shared_ptr<grpc::Channel> getOrCreateChannel(const std::string& endpoint);
    owt::cluster_manager::ClusterManager::Stub* clusterStub();
    std::unique_ptr<owt::conference_agent::ConferenceAgent::Stub> conferenceStub(
        const std::string& endpoint);
    std::string resolveConferenceEndpoint(const std::string& roomId, std::string& errorOut);

    bool verifyToken(const std::string& base64Token,
                     std::string& roomIdOut,
                     std::string& userOut,
                     std::string& roleOut,
                     std::string& errorOut);
    std::string makeReconnectionTicket(const std::string& participantId);

    void registerSession(const std::shared_ptr<WsSession>& session);
    void cleanupClosedSessions();

    PortalConfig m_config;
    boost::asio::io_context m_ioc;
    std::unique_ptr<boost::asio::ip::tcp::acceptor> m_acceptor;
    std::thread m_ioThread;
    std::atomic<bool> m_running{false};
    std::atomic<uint16_t> m_listeningPort{0};
    std::atomic<uint64_t> m_idCounter{1};

    std::mutex m_grpcMutex;
    std::unordered_map<std::string, std::shared_ptr<grpc::Channel>> m_channels;
    std::unique_ptr<owt::cluster_manager::ClusterManager::Stub> m_clusterStub;
    bool m_registeredInCluster = false;

    std::mutex m_sessionMutex;
    std::vector<std::weak_ptr<WsSession>> m_sessions;
};

} // namespace owt_portal

#endif // OWT_PORTAL_SERVER_H_

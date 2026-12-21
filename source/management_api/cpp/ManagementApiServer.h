// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_MANAGEMENT_API_SERVER_H_
#define OWT_MANAGEMENT_API_SERVER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/beast/http.hpp>
#include <grpcpp/grpcpp.h>

#include <logger.h>

#include "ManagementApiConfig.h"
#include "ManagementStore.h"
#include "cluster_manager.grpc.pb.h"
#include "conference_agent.grpc.pb.h"

namespace owt_mgmt {

class ManagementApiServer {
    DECLARE_LOGGER();

public:
    using HttpRequest = boost::beast::http::request<boost::beast::http::string_body>;
    using HttpResponse = boost::beast::http::response<boost::beast::http::string_body>;

    explicit ManagementApiServer(ManagementApiConfig config);
    ~ManagementApiServer();

    ManagementApiServer(const ManagementApiServer&) = delete;
    ManagementApiServer& operator=(const ManagementApiServer&) = delete;

    bool start();
    void stop();

    uint16_t listeningPort() const { return m_listeningPort.load(std::memory_order_acquire); }
    bool isTlsEnabled() const { return m_sslCtx != nullptr; }
    ManagementStore* store() { return &m_store; }

private:
    class HttpSession;
    class SslHttpSession;

    void doAccept();
    HttpResponse handleRequest(const HttpRequest& req);
    static void applyCorsHeaders(HttpResponse& res);
    HttpResponse jsonResponse(boost::beast::http::status status,
                              const nlohmann::json& body,
                              unsigned version);
    HttpResponse textResponse(boost::beast::http::status status,
                              const std::string& body,
                              unsigned version,
                              const std::string& contentType = "text/plain");
    HttpResponse authErrorResponse(unsigned version);

    std::optional<ServiceRecord> authenticate(const HttpRequest& req);
    std::string resolveConferenceEndpoint(const std::string& roomId, bool scheduleIfMissing);
    std::string resolvePortalHost(const std::string& roomId,
                                  const nlohmann::json& preference,
                                  bool& secureOut);

    std::shared_ptr<grpc::Channel> getOrCreateChannel(const std::string& endpoint);
    owt::cluster_manager::ClusterManager::Stub* clusterStub();
    std::unique_ptr<owt::conference_agent::ConferenceAgent::Stub> conferenceStub(
        const std::string& endpoint);

    static nlohmann::json participantToJson(const owt::conference_agent::Participant& p);
    static nlohmann::json streamToJson(const owt::conference_agent::Stream& s);

    ManagementApiConfig m_config;
    ManagementStore m_store;

    boost::asio::io_context m_ioc;
    std::unique_ptr<boost::asio::ssl::context> m_sslCtx;
    std::unique_ptr<boost::asio::ip::tcp::acceptor> m_acceptor;
    std::thread m_ioThread;
    std::atomic<bool> m_running{false};
    std::atomic<uint16_t> m_listeningPort{0};

    std::mutex m_grpcMutex;
    std::unordered_map<std::string, std::shared_ptr<grpc::Channel>> m_channels;
    std::unique_ptr<owt::cluster_manager::ClusterManager::Stub> m_clusterStub;
};

} // namespace owt_mgmt

#endif // OWT_MANAGEMENT_API_SERVER_H_

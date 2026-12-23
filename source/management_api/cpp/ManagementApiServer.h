// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_MANAGEMENT_API_SERVER_H_
#define OWT_MANAGEMENT_API_SERVER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/beast/http.hpp>
#include <grpcpp/grpcpp.h>

#include <JwksClient.h>
#include <Jwt.h>
#include <logger.h>

#include "ManagementApiConfig.h"
#include "ManagementStore.h"
#include "cluster_manager.grpc.pb.h"
#include "conference_agent.grpc.pb.h"

namespace owt_mgmt {

struct AuthPrincipal {
    enum class Kind { AdminUser, OidcUser, ApiKey };
    Kind kind = Kind::ApiKey;
    std::string id;
    std::string name;
    std::string role;
    std::vector<std::string> scopes;

    std::string kindString() const
    {
        switch (kind) {
            case Kind::AdminUser: return "admin_user";
            case Kind::OidcUser: return "oidc_user";
            case Kind::ApiKey: return "api_key";
        }
        return "unknown";
    }

    bool hasScope(std::string_view required) const
    {
        for (const auto& s : scopes) {
            if (s == "*" || s == required) {
                return true;
            }
        }
        return false;
    }
};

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

    [[nodiscard]] uint16_t listeningPort() const noexcept { return m_listeningPort.load(std::memory_order_acquire); }
    [[nodiscard]] bool isTlsEnabled() const noexcept { return m_sslCtx != nullptr; }
    [[nodiscard]] ManagementStore* store() noexcept { return &m_store; }
    [[nodiscard]] const owt_auth::Ed25519KeyPair& signingKey() const noexcept { return m_signingKey; }
    [[nodiscard]] const std::string& internalToken() const noexcept { return m_effectiveInternalToken; }

private:
    class HttpSession;
    class SslHttpSession;

    void doAccept();
    HttpResponse handleRequest(const HttpRequest& req);
    void applyCorsHeaders(const HttpRequest& req, HttpResponse& res) const;
    HttpResponse jsonResponse(const HttpRequest& req,
                              boost::beast::http::status status,
                              const nlohmann::json& body,
                              unsigned version);
    HttpResponse textResponse(const HttpRequest& req,
                              boost::beast::http::status status,
                              const std::string& body,
                              unsigned version,
                              const std::string& contentType = "text/plain");
    HttpResponse authErrorResponse(const HttpRequest& req, unsigned version,
                                   const std::string& message = "Authentication failed");
    HttpResponse forbiddenResponse(const HttpRequest& req, unsigned version,
                                   const std::string& requiredScope);
    void setRefreshCookie(HttpResponse& res, const std::string& rawToken, int maxAgeSec) const;

    std::optional<AuthPrincipal> authenticate(const HttpRequest& req, std::string& errorOut);
    std::string issueAccessToken(const std::string& sub,
                                 const std::string& name,
                                 const std::string& role,
                                 const std::string& kind,
                                 const std::vector<std::string>& scopes) const;
    std::vector<std::string> mapOidcScopes(const nlohmann::json& claims, std::string& roleOut) const;
    bool isOidcEmailAllowed(const nlohmann::json& claims) const;
    nlohmann::json buildAuthConfigJson();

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
    static nlohmann::json apiKeyToJson(const ApiKeyRecord& k);
    static const std::vector<std::string>& allAdminScopes();

    ManagementApiConfig m_config;
    ManagementStore m_store;
    owt_auth::Ed25519KeyPair m_signingKey;
    std::string m_effectiveInternalToken;
    std::unique_ptr<owt_auth::JwksClient> m_oidcJwks;

    boost::asio::io_context m_ioc;
    std::unique_ptr<boost::asio::ssl::context> m_sslCtx;
    std::unique_ptr<boost::asio::ip::tcp::acceptor> m_acceptor;
    std::jthread m_ioThread;
    std::atomic<bool> m_running{false};
    std::atomic<uint16_t> m_listeningPort{0};

    std::mutex m_grpcMutex;
    std::unordered_map<std::string, std::shared_ptr<grpc::Channel>> m_channels;
    std::unique_ptr<owt::cluster_manager::ClusterManager::Stub> m_clusterStub;
};

} // namespace owt_mgmt

#endif // OWT_MANAGEMENT_API_SERVER_H_

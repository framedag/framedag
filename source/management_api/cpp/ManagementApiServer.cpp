// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "ManagementApiServer.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <ranges>
#include <iterator>
#include <string_view>
#include <vector>

#include <asio/ssl/context.hpp>
#include <crow.h>

#include <Crypto.h>
#include <Metrics.h>
#include "CrowBridge.h"

namespace framedag_mgmt {

DEFINE_LOGGER(ManagementApiServer, "framedag.ManagementApiServer");

namespace {

namespace http = framedag_net::http;
using json = nlohmann::json;

int64_t nowSec()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string_view trimView(std::string_view sv) noexcept
{
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) ++start;
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) --end;
    return sv.substr(start, end - start);
}

std::vector<std::string> splitPath(std::string_view target, std::string& queryOut)
{
    const size_t qpos = target.find('?');
    const std::string_view pathOnly = target.substr(0, qpos);
    queryOut = (qpos == std::string_view::npos) ? std::string{} : std::string(target.substr(qpos + 1));

    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos < pathOnly.size()) {
        const size_t slash = pathOnly.find('/', pos);
        const std::string_view seg =
            (slash == std::string_view::npos) ? pathOnly.substr(pos) : pathOnly.substr(pos, slash - pos);
        if (!seg.empty()) {
            parts.emplace_back(seg);
        }
        if (slash == std::string_view::npos) {
            break;
        }
        pos = slash + 1;
    }
    return parts;
}

int parseQueryInt(std::string_view query, std::string_view key, int defaultVal)
{
    const std::string needle = std::string(key) + "=";
    size_t pos = 0;
    while (pos < query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string_view kv = query.substr(pos, amp == std::string_view::npos ? std::string_view::npos : amp - pos);
        if (kv.starts_with(needle)) {
            const std::string_view value = kv.substr(needle.size());
            int v = 0;
            const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), v);
            return (ec == std::errc{} && ptr == value.data() + value.size() && v > 0) ? v : defaultVal;
        }
        if (amp == std::string_view::npos) {
            break;
        }
        pos = amp + 1;
    }
    return defaultVal;
}

std::optional<std::string> readTextFile(const std::string& path)
{
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return std::nullopt;
    }
    return std::string(std::istreambuf_iterator<char>(ifs),
                       std::istreambuf_iterator<char>());
}

std::string extractBearerToken(const ManagementApiServer::HttpRequest& req)
{
    auto it = req.find(http::field::authorization);
    if (it == req.end()) {
        return {};
    }
    const std::string_view val(it->second);
    if (val.size() > 7 && (val.starts_with("Bearer ") || val.starts_with("bearer "))) {
        return std::string(trimView(val.substr(7)));
    }
    return {};
}

std::string extractCookie(const ManagementApiServer::HttpRequest& req, std::string_view name)
{
    auto it = req.find(http::field::cookie);
    if (it == req.end()) {
        return {};
    }
    const std::string_view cookieHdr(it->second);
    const std::string needle = std::string(name) + "=";
    size_t pos = 0;
    while (pos < cookieHdr.size()) {
        const size_t semi = cookieHdr.find(';', pos);
        const std::string_view pair = trimView(
            cookieHdr.substr(pos, semi == std::string_view::npos ? std::string_view::npos : semi - pos));
        if (pair.starts_with(needle)) {
            return std::string(pair.substr(needle.size()));
        }
        if (semi == std::string_view::npos) break;
        pos = semi + 1;
    }
    return {};
}

std::vector<std::string> sanitizeScopes(const json& raw)
{
    std::vector<std::string> out;
    if (!raw.is_array()) return out;
    for (const auto& item : raw) {
        if (item.is_string()) {
            std::string s = item.get<std::string>();
            if (!s.empty() && std::ranges::find(out, s) == out.end()) {
                out.push_back(std::move(s));
            }
        }
    }
    return out;
}

bool claimHasRole(const json& claims, const std::string& claimName, const std::string& roleVal)
{
    if (claimName.empty() || roleVal.empty() || !claims.contains(claimName)) {
        return false;
    }
    const auto& v = claims[claimName];
    if (v.is_string()) {
        return v.get<std::string>() == roleVal;
    }
    if (v.is_array()) {
        for (const auto& item : v) {
            if (item.is_string() && item.get<std::string>() == roleVal) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

const std::vector<std::string>& ManagementApiServer::allAdminScopes()
{
    static const std::vector<std::string> kScopes = {
        "sessions:read",
        "sessions:write",
        "endpoints:manage",
        "tokens:create",
        "keys:manage",
        "users:manage",
        "metrics:read",
    };
    return kScopes;
}

namespace {

struct ManagementHttpMiddleware {
    using Handler = std::function<void(const crow::request&, crow::response&)>;
    struct context {};

    Handler handler;
    Handler afterHandler;

    ManagementHttpMiddleware(Handler h = {}, Handler after = {})
        : handler(std::move(h))
        , afterHandler(std::move(after))
    {
    }

    void before_handle(crow::request& req, crow::response& res, context&)
    {
        if (!handler || req.upgrade) {
            return;
        }
        handler(req, res);
        if (!res.is_completed()) {
            res.end();
        }
    }

    void after_handle(crow::request& req, crow::response& res, context&)
    {
        if (afterHandler) {
            afterHandler(req, res);
        }
    }
};

} // namespace

struct ManagementApiServer::Impl {
    using App = crow::App<ManagementHttpMiddleware>;

    Impl(ManagementApiServer* owner, const ManagementApiConfig& config)
        : m_owner(owner)
    {
        m_app = std::make_unique<App>(
            ManagementHttpMiddleware{
                [this](const crow::request& crowReq, crow::response& crowRes) {
                    const HttpRequest req = framedag_net::crow_bridge::fromCrow(crowReq);
                    const HttpResponse res = m_owner->handleRequest(req);
                    framedag_net::crow_bridge::toCrow(res, crowRes);
                },
                [this](const crow::request& crowReq, crow::response& crowRes) {
                    handleOptionsCors(crowReq, crowRes);
                },
            });

        if (!config.tlsCertFile.empty() && !config.tlsKeyFile.empty()) {
            asio::ssl::context ctx(asio::ssl::context::tls_server);
            ctx.set_options(asio::ssl::context::default_workarounds |
                            asio::ssl::context::no_sslv2 |
                            asio::ssl::context::no_sslv3 |
                            asio::ssl::context::single_dh_use);
            ctx.use_certificate_chain_file(config.tlsCertFile);
            ctx.use_private_key_file(config.tlsKeyFile, asio::ssl::context::pem);
            m_app->ssl(std::move(ctx));
            m_tlsEnabled = true;
        }

        auto& app = *m_app;
        app.loglevel(crow::LogLevel::Warning)
            .bindaddr(config.httpIp)
            .port(config.httpPort)
            .concurrency(1)
            .signal_clear();

        CROW_ROUTE(app, "/").methods(crow::HTTPMethod::Get, crow::HTTPMethod::Post,
                                    crow::HTTPMethod::Put, crow::HTTPMethod::Patch,
                                    crow::HTTPMethod::Delete)
            ([](const crow::request&, crow::response& res) {
                res.code = 404;
                res.end();
            });
        CROW_ROUTE(app, "/<path>").methods(crow::HTTPMethod::Get, crow::HTTPMethod::Post,
                                          crow::HTTPMethod::Put, crow::HTTPMethod::Patch,
                                          crow::HTTPMethod::Delete)
            ([](const crow::request&, crow::response& res, std::string) {
                res.code = 404;
                res.end();
            });
    }

    ~Impl()
    {
        stop();
    }

    bool start()
    {
        m_started = true;
        m_future = m_app->run_async();
        if (m_app->wait_for_server_start(std::chrono::milliseconds(3000)) ==
            std::cv_status::timeout) {
            stop();
            return false;
        }
        return true;
    }

    void stop()
    {
        if (!m_started) {
            return;
        }
        m_started = false;
        m_app->stop();
        if (m_future.valid()) {
            m_future.wait();
        }
    }

    [[nodiscard]] bool tlsEnabled() const noexcept { return m_tlsEnabled; }
    [[nodiscard]] uint16_t port() const noexcept { return m_app->port(); }

private:
    void handleOptionsCors(const crow::request& crowReq, crow::response& crowRes)
    {
        if (crowReq.method != crow::HTTPMethod::Options) {
            return;
        }
        const HttpRequest req = framedag_net::crow_bridge::fromCrow(crowReq);
        HttpResponse response{http::status::no_content, req.version()};
        m_owner->applyCorsHeaders(req, response);
        for (const auto& [name, value] : response.headers().entries()) {
            crowRes.add_header(name, value);
        }
    }

    ManagementApiServer* m_owner;
    bool m_tlsEnabled = false;
    std::unique_ptr<App> m_app;
    std::future<void> m_future;
    bool m_started = false;
};

ManagementApiServer::ManagementApiServer(ManagementApiConfig config)
    : m_config(std::move(config))
{
}

ManagementApiServer::~ManagementApiServer()
{
    stop();
}

bool ManagementApiServer::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return true;
    }

    try {
        m_signingKey = framedag_auth::Ed25519KeyPair::loadOrGenerate(m_config.signingKeyFile);
    } catch (const std::exception& ex) {
        ELOG_ERROR("Failed to initialize Ed25519 signing key: %s", ex.what());
        m_running.store(false, std::memory_order_release);
        return false;
    }

    m_effectiveInternalToken = m_config.internalToken.empty()
                                   ? framedag_auth::randomBase64Url(32)
                                   : m_config.internalToken;

    if (!m_store.open(m_config.dbPath)) {
        ELOG_ERROR("Failed to open SQLite database at %s", m_config.dbPath.c_str());
        m_running.store(false, std::memory_order_release);
        return false;
    }

    // Bootstrap admin user (never silently uses a hardcoded password)
    if (!m_config.bootstrapAdminPassword.empty()) {
        if (!m_store.ensureAdminUser(
                m_config.bootstrapAdminUser, m_config.bootstrapAdminPassword, "admin")) {
            ELOG_ERROR("Failed to ensure bootstrap admin user");
        }
    } else if (!m_store.hasAnyAdminUser()) {
        const std::string generatedPwd = framedag_auth::randomBase64Url(18);
        if (m_store.ensureAdminUser(m_config.bootstrapAdminUser, generatedPwd, "admin")) {
            std::cout << "[framedag_management_api] Generated initial admin credentials -> username: "
                      << m_config.bootstrapAdminUser << " password: " << generatedPwd << '\n';
        } else {
            ELOG_ERROR("Failed to create generated bootstrap admin user");
        }
    }

    // Optional pre-seeded API key (hashed on insert; never stored in plaintext)
    if (!m_config.bootstrapApiKey.empty()) {
        if (auto parsed = framedag_auth::parseApiKey(m_config.bootstrapApiKey)) {
            ApiKeyRecord rec;
            rec.id = parsed->id;
            rec.name = "bootstrap";
            rec.keyPrefix = parsed->prefix;
            rec.secretHash = framedag_auth::sha256Hex(parsed->secret);
            rec.scopes = allAdminScopes();
            rec.createdBy = "system";
            m_store.insertApiKey(rec);
        } else {
            ELOG_WARN("Ignoring invalid bootstrapApiKey (expected framedag_sk_<id>.<secret>)");
        }
    }

    if (m_config.oidc.enabled) {
        framedag_auth::JwksClient::Options jopts;
        jopts.oidcIssuer = m_config.oidc.issuer;
        jopts.jwksUri = m_config.oidc.jwksUri;
        jopts.tlsVerify = m_config.oidc.tlsVerify;
        m_oidcJwks = std::make_unique<framedag_auth::JwksClient>(std::move(jopts));
    } else {
        m_oidcJwks.reset();
    }

    try {
        m_impl = std::make_unique<Impl>(this, m_config);
        if (!m_impl->start()) {
            ELOG_ERROR("Failed to start Management API server %s:%u",
                       m_config.httpIp.c_str(), m_config.httpPort);
            m_impl.reset();
            m_store.close();
            m_running.store(false, std::memory_order_release);
            return false;
        }
        m_tlsEnabled.store(m_impl->tlsEnabled(), std::memory_order_release);
        m_listeningPort.store(m_impl->port(), std::memory_order_release);
    } catch (const std::exception& ex) {
        ELOG_ERROR("Failed to start Management API server %s:%u: %s",
                   m_config.httpIp.c_str(), m_config.httpPort, ex.what());
        m_impl.reset();
        m_tlsEnabled.store(false, std::memory_order_release);
        m_listeningPort.store(0, std::memory_order_release);
        m_store.close();
        m_running.store(false, std::memory_order_release);
        return false;
    }

    ELOG_INFO("ManagementApiServer listening on %s://%s:%u (kid=%s, oidc=%s, db=%s)",
              isTlsEnabled() ? "https" : "http",
              m_config.httpIp.c_str(),
              listeningPort(),
              m_signingKey.kid.c_str(),
              m_config.oidc.enabled ? "enabled" : "disabled",
              m_config.dbPath.c_str());
    return true;
}

void ManagementApiServer::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (m_impl) {
        m_impl->stop();
        m_impl.reset();
    }
    m_tlsEnabled.store(false, std::memory_order_release);
    m_listeningPort.store(0, std::memory_order_release);
    m_store.close();
}

void ManagementApiServer::applyCorsHeaders(const HttpRequest& req, HttpResponse& res) const
{
    auto originIt = req.find(http::field::origin);
    if (m_config.corsAllowedOrigin == "*" && originIt != req.end()) {
        res.set(http::field::access_control_allow_origin, originIt->second);
        res.set(http::field::vary, "Origin");
        res.set(http::field::access_control_allow_credentials, "true");
    } else if (m_config.corsAllowedOrigin != "*") {
        res.set(http::field::access_control_allow_origin, m_config.corsAllowedOrigin);
        res.set(http::field::vary, "Origin");
        res.set(http::field::access_control_allow_credentials, "true");
    } else {
        res.set(http::field::access_control_allow_origin, "*");
    }
    res.set(http::field::access_control_allow_methods, "GET, POST, PUT, PATCH, DELETE, OPTIONS");
    res.set(http::field::access_control_allow_headers, "Content-Type, Authorization");
}

ManagementApiServer::HttpResponse ManagementApiServer::jsonResponse(
    const HttpRequest& req, framedag_net::http::Status status, const json& body, unsigned version)
{
    HttpResponse res{status, version};
    res.set(http::field::content_type, "application/json");
    applyCorsHeaders(req, res);
    res.body() = body.dump();
    res.prepare_payload();
    return res;
}

ManagementApiServer::HttpResponse ManagementApiServer::textResponse(
    const HttpRequest& req,
    framedag_net::http::Status status,
    const std::string& body,
    unsigned version,
    const std::string& contentType)
{
    HttpResponse res{status, version};
    res.set(http::field::content_type, contentType);
    applyCorsHeaders(req, res);
    res.body() = body;
    res.prepare_payload();
    return res;
}

ManagementApiServer::HttpResponse ManagementApiServer::authErrorResponse(
    const HttpRequest& req, unsigned version, const std::string& message)
{
    HttpResponse res{http::status::unauthorized, version};
    res.set(http::field::www_authenticate, "Bearer realm=\"" + m_config.issuer + "\"");
    res.set(http::field::content_type, "application/json");
    applyCorsHeaders(req, res);
    res.body() = json{{"error", {{"code", 401}, {"message", message}}}}.dump();
    res.prepare_payload();
    return res;
}

ManagementApiServer::HttpResponse ManagementApiServer::forbiddenResponse(
    const HttpRequest& req, unsigned version, const std::string& requiredScope)
{
    return jsonResponse(
        req,
        http::status::forbidden,
        json{{"error", {{"code", 403}, {"message", "Insufficient scope: " + requiredScope}}}},
        version);
}

void ManagementApiServer::setRefreshCookie(HttpResponse& res,
                                           const std::string& rawToken,
                                           int maxAgeSec) const
{
    std::string cookie = "framedag_refresh=" + rawToken +
                         "; HttpOnly; SameSite=Lax; Path=/v1/auth; Max-Age=" +
                         std::to_string(maxAgeSec);
    if (isTlsEnabled()) {
        cookie += "; Secure";
    }
    res.set(http::field::set_cookie, cookie);
}

std::string ManagementApiServer::issueAccessToken(const std::string& sub,
                                                  const std::string& name,
                                                  const std::string& role,
                                                  const std::string& kind,
                                                  const std::vector<std::string>& scopes) const
{
    const int64_t now = nowSec();
    json claims = {
        {"iss", m_config.issuer},
        {"aud", "framedag-management-api"},
        {"sub", sub},
        {"name", name},
        {"role", role},
        {"kind", kind},
        {"type", "access"},
        {"scopes", scopes},
        {"jti", "acc_" + framedag_auth::randomHex(8)},
        {"iat", now},
        {"nbf", now},
        {"exp", now + m_config.accessTokenTtlSec},
    };
    return framedag_auth::signJwtEd25519(claims, m_signingKey);
}

bool ManagementApiServer::isOidcEmailAllowed(const json& claims) const
{
    if (m_config.oidc.allowedEmails.empty()) {
        return true;
    }
    const std::string email = claims.value("email", "");
    if (email.empty()) {
        return false;
    }
    for (const auto& allowed : m_config.oidc.allowedEmails) {
        if (allowed == email) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> ManagementApiServer::mapOidcScopes(const json& claims,
                                                            std::string& roleOut) const
{
    if (claimHasRole(claims, m_config.oidc.roleClaim, m_config.oidc.adminRoleValue)) {
        roleOut = "admin";
        return allAdminScopes();
    }
    roleOut = "operator";
    return m_config.oidc.defaultScopes;
}

json ManagementApiServer::buildAuthConfigJson()
{
    json out = {
        {"issuer", m_config.issuer},
        {"localEnabled", true},
        {"apiKeyPrefix", "framedag_sk_"},
        {"jwksUri", "/.well-known/jwks.json"},
        {"oidc", {{"enabled", m_config.oidc.enabled}}},
    };
    if (m_config.oidc.enabled) {
        std::string authEp = m_config.oidc.authorizationEndpoint;
        std::string tokenEp = m_config.oidc.tokenEndpoint;
        std::string jwksUri = m_config.oidc.jwksUri;
        if (m_oidcJwks && (authEp.empty() || tokenEp.empty() || jwksUri.empty())) {
            std::string discErr;
            if (auto disc = m_oidcJwks->discovery(discErr)) {
                if (authEp.empty()) authEp = disc->authorizationEndpoint;
                if (tokenEp.empty()) tokenEp = disc->tokenEndpoint;
                if (jwksUri.empty()) jwksUri = disc->jwksUri;
            }
        }
        out["oidc"] = {
            {"enabled", true},
            {"issuer", m_config.oidc.issuer},
            {"clientId", m_config.oidc.clientId},
            {"authorizationEndpoint", authEp},
            {"redirectUri", m_config.oidc.redirectUri},
            {"scopes", m_config.oidc.scopes},
        };
    }
    return out;
}

std::optional<AuthPrincipal> ManagementApiServer::authenticate(const HttpRequest& req,
                                                               std::string& errorOut)
{
    const std::string token = extractBearerToken(req);
    if (token.empty()) {
        errorOut = "Missing Bearer token";
        return std::nullopt;
    }

    // 1. Prefixed Scoped API Key (framedag_sk_<id>.<secret>)
    if (framedag_auth::isApiKeyFormat(token)) {
        auto parsed = framedag_auth::parseApiKey(token);
        if (!parsed) {
            errorOut = "Malformed API key";
            return std::nullopt;
        }
        auto rec = m_store.getApiKeyById(parsed->id);
        if (!rec) {
            errorOut = "Unknown API key";
            return std::nullopt;
        }
        if (rec->revokedAtSec != 0) {
            errorOut = "API key has been revoked";
            return std::nullopt;
        }
        if (rec->expiresAtSec > 0 && rec->expiresAtSec <= nowSec()) {
            errorOut = "API key has expired";
            return std::nullopt;
        }
        const std::string computedHash = framedag_auth::sha256Hex(parsed->secret);
        if (!framedag_auth::constantTimeEquals(computedHash, rec->secretHash)) {
            errorOut = "Invalid API key secret";
            return std::nullopt;
        }
        m_store.touchApiKeyLastUsed(rec->id);
        AuthPrincipal p;
        p.kind = AuthPrincipal::Kind::ApiKey;
        p.id = rec->id;
        p.name = rec->name;
        p.role = "api_key";
        p.scopes = rec->scopes;
        return p;
    }

    // 2. Local Ed25519 Access JWT
    {
        framedag_auth::JwtVerifyOptions opts;
        opts.expectedIssuer = m_config.issuer;
        opts.expectedAudience = "framedag-management-api";
        opts.expectedType = "access";
        json payload;
        std::string jwtErr;
        if (framedag_auth::verifyJwtWithJwk(token, m_signingKey.toPublicJwk(), opts, payload, jwtErr)) {
            AuthPrincipal p;
            const std::string kindStr = payload.value("kind", "admin_user");
            p.kind = (kindStr == "oidc_user") ? AuthPrincipal::Kind::OidcUser
                                              : AuthPrincipal::Kind::AdminUser;
            p.id = payload.value("sub", "");
            p.name = payload.value("name", p.id);
            p.role = payload.value("role", "admin");
            if (payload.contains("scopes") && payload["scopes"].is_array()) {
                p.scopes = sanitizeScopes(payload["scopes"]);
            }
            return p;
        }
        errorOut = jwtErr;
    }

    // 3. Direct OIDC Bearer JWT (if enabled)
    if (m_config.oidc.enabled && m_oidcJwks) {
        framedag_auth::JwtVerifyOptions opts;
        opts.expectedIssuer = m_config.oidc.issuer;
        opts.expectedAudience = m_config.oidc.clientId;
        json payload;
        std::string oidcErr;
        if (m_oidcJwks->verifyJwt(token, opts, payload, oidcErr)) {
            if (!isOidcEmailAllowed(payload)) {
                errorOut = "OIDC email not allowed";
                return std::nullopt;
            }
            AuthPrincipal p;
            p.kind = AuthPrincipal::Kind::OidcUser;
            p.id = payload.value("sub", "");
            p.name = payload.value("preferred_username",
                                   payload.value("email", payload.value("name", p.id)));
            p.scopes = mapOidcScopes(payload, p.role);
            return p;
        }
        errorOut = oidcErr;
    }

    return std::nullopt;
}

std::shared_ptr<grpc::Channel> ManagementApiServer::getOrCreateChannel(const std::string& endpoint)
{
    std::scoped_lock lock(m_grpcMutex);
    auto it = m_channels.find(endpoint);
    if (it != m_channels.end()) {
        return it->second;
    }
    auto ch = grpc::CreateChannel(endpoint, grpc::InsecureChannelCredentials());
    m_channels[endpoint] = ch;
    return ch;
}

framedag::cluster_manager::ClusterManager::Stub* ManagementApiServer::clusterStub()
{
    if (m_config.clusterManagerAddress.empty()) {
        return nullptr;
    }
    std::scoped_lock lock(m_grpcMutex);
    if (!m_clusterStub) {
        auto ch = grpc::CreateChannel(
            m_config.clusterManagerAddress, grpc::InsecureChannelCredentials());
        m_channels[m_config.clusterManagerAddress] = ch;
        m_clusterStub = framedag::cluster_manager::ClusterManager::NewStub(ch);
    }
    return m_clusterStub.get();
}

std::unique_ptr<framedag::media_hub::MediaHub::Stub> ManagementApiServer::mediaHubStub(
    const std::string& endpoint)
{
    return framedag::media_hub::MediaHub::NewStub(getOrCreateChannel(endpoint));
}

std::string ManagementApiServer::resolveMediaHubEndpoint(const std::string& sessionId,
                                                           bool scheduleIfMissing)
{
    if (auto* cm = clusterStub()) {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_purpose("media_hub");
        req.set_task(sessionId);
        framedag::SimpleReply rep;
        if (cm->GetScheduled(&ctx, req, &rep).ok() && !rep.message().empty()) {
            grpc::ClientContext actx;
            framedag::cluster_manager::TaskRequest areq;
            areq.set_id(rep.message());
            framedag::cluster_manager::JoinInfo info;
            if (cm->GetWorkerAttr(&actx, areq, &info).ok()) {
                const int port =
                    info.info().grpcport() > 0 ? info.info().grpcport() : info.info().port();
                if (!info.info().ip().empty() && port > 0) {
                    return info.info().ip() + ":" + std::to_string(port);
                }
            }
        }
        if (scheduleIfMissing) {
            grpc::ClientContext sctx;
            framedag::cluster_manager::ScheduleRequest sreq;
            sreq.set_purpose("media_hub");
            sreq.set_task(sessionId);
            sreq.set_reservetime(60000);
            framedag::cluster_manager::JoinInfo info;
            if (cm->Schedule(&sctx, sreq, &info).ok()) {
                const int port =
                    info.info().grpcport() > 0 ? info.info().grpcport() : info.info().port();
                if (!info.info().ip().empty() && port > 0) {
                    return info.info().ip() + ":" + std::to_string(port);
                }
            }
        }
    }
    return m_config.mediaHubAddress;
}

std::string ManagementApiServer::resolvePortalHost(const std::string& sessionId,
                                                   const json& preference,
                                                   bool& secureOut)
{
    secureOut = m_config.portalSecure;
    if (auto* cm = clusterStub()) {
        grpc::ClientContext ctx;
        framedag::cluster_manager::ScheduleRequest req;
        req.set_purpose("portal");
        req.set_task(sessionId);
        req.set_reservetime(60000);
        if (preference.is_object()) {
            if (preference.contains("region") && preference["region"].is_string()) {
                req.mutable_preference()->set_region(preference["region"].get<std::string>());
            }
            if (preference.contains("isp") && preference["isp"].is_string()) {
                req.mutable_preference()->set_isp(preference["isp"].get<std::string>());
            }
        }
        framedag::cluster_manager::JoinInfo info;
        if (cm->Schedule(&ctx, req, &info).ok()) {
            const int port = info.info().port() > 0 ? info.info().port() : info.info().grpcport();
            if (!info.info().ip().empty() && port > 0) {
                secureOut = info.info().ssl();
                return info.info().ip() + ":" + std::to_string(port);
            }
        }
    }
    return m_config.portalHost;
}

json ManagementApiServer::endpointToJson(const framedag::media_hub::Endpoint& p)
{
    json j = {
        {"id", p.id()},
        {"user", p.user()},
        {"role", p.role()},
    };
    if (p.has_permission()) {
        j["permission"] = {
            {"publish", {{"audio", p.permission().publish().audio()},
                         {"video", p.permission().publish().video()}}},
            {"subscribe", {{"audio", p.permission().subscribe().audio()},
                           {"video", p.permission().subscribe().video()}}},
        };
    }
    return j;
}

json ManagementApiServer::mediaStreamToJson(const framedag::media_hub::MediaStream& s)
{
    json tracks = json::array();
    for (const auto& t : s.media().tracks()) {
        json tj = {
            {"id", t.id()},
            {"type", t.type()},
            {"status", t.status()},
            {"mid", t.mid()},
        };
        if (t.has_format()) {
            tj["format"] = {{"codec", t.format().codec()}};
        }
        tracks.push_back(std::move(tj));
    }
    json inViews = json::array();
    for (const auto& v : s.info().inviews()) {
        inViews.push_back(v);
    }
    return json{
        {"id", s.id()},
        {"type", s.type()},
        {"media", {{"tracks", tracks}}},
        {"info", {{"owner", s.info().owner()},
                  {"type", s.info().type()},
                  {"inViews", inViews},
                  {"label", s.info().label()}}},
    };
}

json ManagementApiServer::apiKeyToJson(const ApiKeyRecord& k)
{
    return json{
        {"id", k.id},
        {"name", k.name},
        {"prefix", k.keyPrefix},
        {"scopes", k.scopes},
        {"expiresAt", k.expiresAtSec},
        {"revokedAt", k.revokedAtSec},
        {"revoked", k.revokedAtSec != 0},
        {"lastUsedAt", k.lastUsedAtMs},
        {"createdBy", k.createdBy},
        {"createdAt", k.createdAtMs},
    };
}

ManagementApiServer::HttpResponse ManagementApiServer::handleRequest(const HttpRequest& req)
{
    const unsigned ver = req.version();
    const auto method = req.method();
    std::string query;
    const auto parts = splitPath(std::string(req.target()), query);

    framedag_base::MetricsRegistry::instance().incrementCounter(
        "framedag_mgmt_http_requests_total", 1.0, "Total HTTP requests handled by framedag_management_api");

    // CORS preflight
    if (method == http::verb::options) {
        HttpResponse res{http::status::no_content, ver};
        applyCorsHeaders(req, res);
        res.prepare_payload();
        return res;
    }

    // Optional static demo serving
    if (method == http::verb::get && !m_config.demoDir.empty() &&
        (parts.empty() || (parts.size() == 1 && (parts[0] == "index.html" || parts[0] == "demo")))) {
        if (std::string(req.target()).find("..") != std::string::npos) {
            return jsonResponse(req, http::status::forbidden, json{{"error", "forbidden"}}, ver);
        }
        std::string demoPath = m_config.demoDir;
        if (!demoPath.empty() && demoPath.back() != '/') {
            demoPath.push_back('/');
        }
        demoPath += "index.html";
        auto html = readTextFile(demoPath);
        if (!html) {
            return jsonResponse(req, http::status::not_found, json{{"error", "demo not found"}}, ver);
        }
        return textResponse(req, http::status::ok, *html, ver, "text/html; charset=utf-8");
    }

    // Public endpoints
    if (method == http::verb::get && parts.size() == 1 && parts[0] == "health") {
        return jsonResponse(req, http::status::ok, json{{"status", "ok"}}, ver);
    }
    if (method == http::verb::get && parts.size() == 2 &&
        parts[0] == ".well-known" && parts[1] == "jwks.json") {
        return jsonResponse(req, http::status::ok, json{{"keys", json::array({m_signingKey.toPublicJwk()})}}, ver);
    }
    if (method == http::verb::get && parts.size() == 1 && parts[0] == "metrics") {
        return textResponse(req,
                            http::status::ok,
                            framedag_base::MetricsRegistry::instance().renderPrometheus(),
                            ver,
                            "text/plain; version=0.0.4; charset=utf-8");
    }

    // ---------- Internal Token Consumption (requires internal bearer token) ----------
    if (method == http::verb::post && parts.size() == 3 &&
        parts[0] == "internal" && parts[1] == "tokens" && parts[2] == "consume") {
        const std::string presented = extractBearerToken(req);
        if (presented.empty() || !framedag_auth::constantTimeEquals(presented, m_effectiveInternalToken)) {
            framedag_base::MetricsRegistry::instance().incrementCounter(
                "framedag_mgmt_auth_failures_total", 1.0, "Total authentication failures");
            return authErrorResponse(req, ver, "Invalid internal token");
        }
        auto body = json::parse(req.body(), nullptr, false);
        if (body.is_discarded() || !body.contains("token") || !body["token"].is_string()) {
            return jsonResponse(req, http::status::bad_request, json{{"error", "missing token field"}}, ver);
        }
        framedag_auth::JwtVerifyOptions opts;
        opts.expectedIssuer = m_config.issuer;
        json payload;
        std::string jwtErr;
        if (!framedag_auth::verifyJwtWithJwk(
                body["token"].get<std::string>(), m_signingKey.toPublicJwk(), opts, payload, jwtErr)) {
            return jsonResponse(req, http::status::unauthorized, json{{"error", jwtErr}}, ver);
        }
        const std::string jti = payload.value("jti", "");
        auto rec = m_store.consumeTokenJti(jti, nowSec());
        if (!rec) {
            return jsonResponse(
                req, http::status::unauthorized, json{{"error", "token expired or already used"}}, ver);
        }
        framedag_base::MetricsRegistry::instance().incrementCounter(
            "framedag_mgmt_tokens_verified_total", 1.0, "Total session tokens verified and consumed");
        return jsonResponse(req, http::status::ok,
                            json{{"jti", rec->jti},
                                 {"session", rec->sessionId},
                                 {"user", rec->user},
                                 {"role", rec->role},
                                 {"host", rec->host},
                                 {"secure", rec->secure}},
                            ver);
    }

    // ---------- Public Auth Routes (/v1/auth/*) ----------
    if (parts.size() >= 3 && parts[0] == "v1" && parts[1] == "auth") {
        if (parts.size() == 3 && parts[2] == "config" && method == http::verb::get) {
            return jsonResponse(req, http::status::ok, buildAuthConfigJson(), ver);
        }

        if (parts.size() == 3 && parts[2] == "login" && method == http::verb::post) {
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.is_object()) {
                return jsonResponse(req, http::status::bad_request, json{{"error", "Invalid JSON"}}, ver);
            }
            const std::string username = body.value("username", "");
            const std::string password = body.value("password", "");
            auto user = m_store.getAdminByUsername(username);
            if (!user || user->disabled || !framedag_auth::verifyPasswordScrypt(password, user->passwordHash)) {
                framedag_base::MetricsRegistry::instance().incrementCounter(
                    "framedag_mgmt_auth_failures_total", 1.0, "Total authentication failures");
                return authErrorResponse(req, ver, "Invalid username or password");
            }
            const auto& scopes = allAdminScopes();
            const std::string accessToken =
                issueAccessToken(user->id, user->username, user->role, "admin_user", scopes);
            const std::string rawRefresh = framedag_auth::randomBase64Url(32);
            const int64_t expSec = nowSec() + m_config.refreshTokenTtlSec;
            m_store.createRefreshSession(
                user->id, user->username, scopes, framedag_auth::sha256Hex(rawRefresh), expSec);
            m_store.appendAuditLog(user->id, "admin_user", "auth.login", user->username, 200);

            auto res = jsonResponse(req, http::status::ok,
                                    json{{"accessToken", accessToken},
                                         {"tokenType", "Bearer"},
                                         {"expiresIn", m_config.accessTokenTtlSec},
                                         {"user", {{"id", user->id},
                                                   {"name", user->username},
                                                   {"role", user->role},
                                                   {"kind", "admin_user"},
                                                   {"scopes", scopes}}}},
                                    ver);
            setRefreshCookie(res, rawRefresh, m_config.refreshTokenTtlSec);
            return res;
        }

        if (parts.size() == 4 && parts[2] == "oidc" && parts[3] == "exchange" &&
            method == http::verb::post) {
            if (!m_config.oidc.enabled || !m_oidcJwks) {
                return jsonResponse(req, http::status::not_found,
                                    json{{"error", "OIDC login is not enabled"}}, ver);
            }
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.is_object()) {
                return jsonResponse(req, http::status::bad_request, json{{"error", "Invalid JSON"}}, ver);
            }

            std::string idToken = body.value("idToken", "");
            if (idToken.empty() && body.contains("code") && body["code"].is_string()) {
                std::string tokenEp = m_config.oidc.tokenEndpoint;
                if (tokenEp.empty()) {
                    std::string discErr;
                    if (auto disc = m_oidcJwks->discovery(discErr)) {
                        tokenEp = disc->tokenEndpoint;
                    }
                }
                if (tokenEp.empty()) {
                    return jsonResponse(req, http::status::bad_gateway,
                                        json{{"error", "OIDC token_endpoint unavailable"}}, ver);
                }
                const std::string redirectUri =
                    body.value("redirectUri", m_config.oidc.redirectUri);
                std::vector<std::pair<std::string, std::string>> form = {
                    {"grant_type", "authorization_code"},
                    {"code", body["code"].get<std::string>()},
                    {"client_id", m_config.oidc.clientId},
                    {"redirect_uri", redirectUri},
                };
                if (!m_config.oidc.clientSecret.empty()) {
                    form.emplace_back("client_secret", m_config.oidc.clientSecret);
                }
                if (body.contains("codeVerifier") && body["codeVerifier"].is_string()) {
                    form.emplace_back("code_verifier", body["codeVerifier"].get<std::string>());
                }
                auto exRes = framedag_auth::httpPostFormJson(tokenEp, form, 6000, m_config.oidc.tlsVerify);
                if (!exRes.ok || !exRes.body.is_object()) {
                    return jsonResponse(req, http::status::unauthorized,
                                        json{{"error", exRes.error.empty() ? "OIDC code exchange failed" : exRes.error}},
                                        ver);
                }
                idToken = exRes.body.value("id_token", "");
            }

            if (idToken.empty()) {
                return jsonResponse(req, http::status::bad_request,
                                    json{{"error", "Provide idToken or authorization code"}}, ver);
            }

            framedag_auth::JwtVerifyOptions opts;
            opts.expectedIssuer = m_config.oidc.issuer;
            opts.expectedAudience = m_config.oidc.clientId;
            json claims;
            std::string verifyErr;
            if (!m_oidcJwks->verifyJwt(idToken, opts, claims, verifyErr)) {
                framedag_base::MetricsRegistry::instance().incrementCounter(
                    "framedag_mgmt_auth_failures_total", 1.0, "Total authentication failures");
                return authErrorResponse(req, ver, "OIDC verification failed: " + verifyErr);
            }
            if (!isOidcEmailAllowed(claims)) {
                return jsonResponse(req, http::status::forbidden,
                                    json{{"error", "Email is not allowed to access this console"}}, ver);
            }

            std::string role;
            auto scopes = mapOidcScopes(claims, role);
            const std::string sub = "oidc:" + claims.value("sub", "");
            const std::string displayName = claims.value(
                "preferred_username", claims.value("email", claims.value("name", sub)));

            const std::string accessToken =
                issueAccessToken(sub, displayName, role, "oidc_user", scopes);
            const std::string rawRefresh = framedag_auth::randomBase64Url(32);
            const int64_t expSec = nowSec() + m_config.refreshTokenTtlSec;
            m_store.createRefreshSession(
                sub, displayName, scopes, framedag_auth::sha256Hex(rawRefresh), expSec);
            m_store.appendAuditLog(sub, "oidc_user", "auth.oidc_login", displayName, 200);

            auto res = jsonResponse(req, http::status::ok,
                                    json{{"accessToken", accessToken},
                                         {"tokenType", "Bearer"},
                                         {"expiresIn", m_config.accessTokenTtlSec},
                                         {"user", {{"id", sub},
                                                   {"name", displayName},
                                                   {"role", role},
                                                   {"kind", "oidc_user"},
                                                   {"email", claims.value("email", "")},
                                                   {"scopes", scopes}}}},
                                    ver);
            setRefreshCookie(res, rawRefresh, m_config.refreshTokenTtlSec);
            return res;
        }

        if (parts.size() == 3 && parts[2] == "refresh" && method == http::verb::post) {
            std::string rawRefresh = extractCookie(req, "framedag_refresh");
            if (rawRefresh.empty()) {
                auto body = json::parse(req.body(), nullptr, false);
                if (!body.is_discarded() && body.is_object()) {
                    rawRefresh = body.value("refreshToken", "");
                }
            }
            if (rawRefresh.empty()) {
                return authErrorResponse(req, ver, "Missing refresh token");
            }
            const std::string newRawRefresh = framedag_auth::randomBase64Url(32);
            const int64_t newExpSec = nowSec() + m_config.refreshTokenTtlSec;
            auto rotated = m_store.rotateRefreshSession(
                framedag_auth::sha256Hex(rawRefresh),
                framedag_auth::sha256Hex(newRawRefresh),
                newExpSec,
                nowSec());
            if (!rotated) {
                auto res = authErrorResponse(req, ver, "Refresh token invalid or expired");
                setRefreshCookie(res, "", 0);
                return res;
            }
            const std::string kindStr =
                rotated->userId.starts_with("oidc:") ? "oidc_user" : "admin_user";
            const bool isAdmin = std::ranges::find(rotated->scopes, "keys:manage") != rotated->scopes.end();
            const std::string role = isAdmin ? "admin" : "operator";
            const std::string accessToken = issueAccessToken(
                rotated->userId, rotated->subject, role, kindStr, rotated->scopes);

            auto res = jsonResponse(req, http::status::ok,
                                    json{{"accessToken", accessToken},
                                         {"tokenType", "Bearer"},
                                         {"expiresIn", m_config.accessTokenTtlSec},
                                         {"user", {{"id", rotated->userId},
                                                   {"name", rotated->subject},
                                                   {"role", role},
                                                   {"kind", kindStr},
                                                   {"scopes", rotated->scopes}}}},
                                    ver);
            setRefreshCookie(res, newRawRefresh, m_config.refreshTokenTtlSec);
            return res;
        }

        if (parts.size() == 3 && parts[2] == "logout" && method == http::verb::post) {
            std::string rawRefresh = extractCookie(req, "framedag_refresh");
            if (rawRefresh.empty()) {
                auto body = json::parse(req.body(), nullptr, false);
                if (!body.is_discarded() && body.is_object()) {
                    rawRefresh = body.value("refreshToken", "");
                }
            }
            if (!rawRefresh.empty()) {
                m_store.revokeRefreshSessionByHash(framedag_auth::sha256Hex(rawRefresh), nowSec());
            }
            auto res = jsonResponse(req, http::status::ok, json{{"ok", true}}, ver);
            setRefreshCookie(res, "", 0);
            return res;
        }
    }

    // ---------- Protected /v1/* Routes ----------
    std::string authErr;
    auto principal = authenticate(req, authErr);
    if (!principal) {
        framedag_base::MetricsRegistry::instance().incrementCounter(
            "framedag_mgmt_auth_failures_total", 1.0, "Total authentication failures");
        return authErrorResponse(req, ver, authErr.empty() ? "Authentication failed" : authErr);
    }

    if (parts.size() < 2 || parts[0] != "v1") {
        return jsonResponse(req, http::status::not_found, json{{"error", "not found"}}, ver);
    }

    // GET /v1/auth/me
    if (parts.size() == 3 && parts[1] == "auth" && parts[2] == "me" && method == http::verb::get) {
        return jsonResponse(req, http::status::ok,
                            json{{"id", principal->id},
                                 {"name", principal->name},
                                 {"role", principal->role},
                                 {"kind", principal->kindString()},
                                 {"scopes", principal->scopes}},
                            ver);
    }

    // ---------- /v1/api-keys ----------
    if (parts[1] == "api-keys") {
        if (!principal->hasScope("keys:manage")) {
            return forbiddenResponse(req, ver, "keys:manage");
        }
        if (parts.size() == 2 && method == http::verb::get) {
            json arr = json::array();
            for (const auto& k : m_store.listApiKeys()) {
                arr.push_back(apiKeyToJson(k));
            }
            return jsonResponse(req, http::status::ok, arr, ver);
        }
        if (parts.size() == 2 && method == http::verb::post) {
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.is_object() ||
                !body.contains("name") || !body["name"].is_string() ||
                body["name"].get<std::string>().empty()) {
                return jsonResponse(req, http::status::bad_request,
                                    json{{"error", "name is required"}}, ver);
            }
            auto scopes = body.contains("scopes") ? sanitizeScopes(body["scopes"])
                                                  : std::vector<std::string>{"sessions:read"};
            if (scopes.empty()) {
                return jsonResponse(req, http::status::bad_request,
                                    json{{"error", "at least one scope is required"}}, ver);
            }
            int64_t expiresAtSec = 0;
            if (body.contains("expiresInSec") && body["expiresInSec"].is_number_integer()) {
                const int64_t ttl = body["expiresInSec"].get<int64_t>();
                if (ttl > 0) expiresAtSec = nowSec() + ttl;
            }
            auto gen = framedag_auth::generateApiKey();
            ApiKeyRecord rec;
            rec.id = gen.id;
            rec.name = body["name"].get<std::string>();
            rec.keyPrefix = gen.prefix;
            rec.secretHash = gen.secretHash;
            rec.scopes = std::move(scopes);
            rec.expiresAtSec = expiresAtSec;
            rec.createdBy = principal->name;
            auto inserted = m_store.insertApiKey(rec);
            if (!inserted) {
                return jsonResponse(req, http::status::internal_server_error,
                                    json{{"error", "failed to create API key"}}, ver);
            }
            m_store.appendAuditLog(
                principal->id, principal->kindString(), "api_key.create", inserted->id, 200);
            json out = apiKeyToJson(*inserted);
            out["key"] = gen.fullKey; // Returned strictly once on creation
            return jsonResponse(req, http::status::ok, out, ver);
        }
        if (parts.size() == 4 && parts[3] == "revoke" && method == http::verb::post) {
            if (!m_store.revokeApiKey(parts[2], nowSec())) {
                return jsonResponse(req, http::status::not_found,
                                    json{{"error", "API key not found or already revoked"}}, ver);
            }
            m_store.appendAuditLog(
                principal->id, principal->kindString(), "api_key.revoke", parts[2], 200);
            return jsonResponse(req, http::status::ok, json{{"ok", true}, {"id", parts[2]}}, ver);
        }
        if (parts.size() == 3 && method == http::verb::delete_) {
            if (!m_store.deleteApiKey(parts[2])) {
                return jsonResponse(req, http::status::not_found,
                                    json{{"error", "API key not found"}}, ver);
            }
            m_store.appendAuditLog(
                principal->id, principal->kindString(), "api_key.delete", parts[2], 200);
            return jsonResponse(req, http::status::ok, json{{"ok", true}, {"id", parts[2]}}, ver);
        }
        return jsonResponse(req, http::status::not_found, json{{"error", "not found"}}, ver);
    }

    // ---------- /v1/audit-logs ----------
    if (parts[1] == "audit-logs" && parts.size() == 2 && method == http::verb::get) {
        if (!principal->hasScope("keys:manage")) {
            return forbiddenResponse(req, ver, "keys:manage");
        }
        const int limit = parseQueryInt(query, "limit", 100);
        json arr = json::array();
        for (const auto& a : m_store.listAuditLogs(limit)) {
            arr.push_back({{"id", a.id},
                           {"actorId", a.actorId},
                           {"actorKind", a.actorKind},
                           {"action", a.action},
                           {"resource", a.resource},
                           {"statusCode", a.statusCode},
                           {"createdAt", a.createdAtMs}});
        }
        return jsonResponse(req, http::status::ok, arr, ver);
    }

    // ---------- /v1/sessions ----------
    if (parts[1] == "sessions") {
        // POST /v1/sessions
        if (parts.size() == 2 && method == http::verb::post) {
            if (!principal->hasScope("sessions:write")) {
                return forbiddenResponse(req, ver, "sessions:write");
            }
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.contains("name") || !body["name"].is_string() ||
                body["name"].get<std::string>().empty()) {
                return jsonResponse(req, http::status::bad_request,
                                    json{{"error", "Invalid request body"}}, ver);
            }
            json options = body.contains("options") && body["options"].is_object()
                               ? body["options"]
                               : json::object();
            auto session = m_store.createMediaSession(principal->id, body["name"].get<std::string>(), options);
            if (!session) {
                return jsonResponse(req, http::status::internal_server_error,
                                    json{{"error", "Create session failed"}}, ver);
            }
            framedag_base::MetricsRegistry::instance().incrementCounter(
                "framedag_mgmt_sessions_created_total", 1.0, "Total sessions created");
            m_store.appendAuditLog(
                principal->id, principal->kindString(), "session.create", (*session)["_id"].get<std::string>(), 200);
            return jsonResponse(req, http::status::ok, *session, ver);
        }

        // GET /v1/sessions
        if (parts.size() == 2 && method == http::verb::get) {
            if (!principal->hasScope("sessions:read")) {
                return forbiddenResponse(req, ver, "sessions:read");
            }
            const int page = parseQueryInt(query, "page", 1);
            const int perPage = parseQueryInt(query, "per_page", 50);
            json arr = json::array();
            for (const auto& r : m_store.listMediaSessions(page, perPage)) {
                arr.push_back(r);
            }
            return jsonResponse(req, http::status::ok, arr, ver);
        }

        const std::string& sessionId = parts[2];
        auto session = m_store.getMediaSessionById(sessionId);
        if (!session) {
            return jsonResponse(req, http::status::not_found, json{{"error", "MediaSession not found"}}, ver);
        }

        // /v1/sessions/:session
        if (parts.size() == 3) {
            if (method == http::verb::get) {
                if (!principal->hasScope("sessions:read")) {
                    return forbiddenResponse(req, ver, "sessions:read");
                }
                return jsonResponse(req, http::status::ok, *session, ver);
            }
            if (method == http::verb::put) {
                if (!principal->hasScope("sessions:write")) {
                    return forbiddenResponse(req, ver, "sessions:write");
                }
                auto body = json::parse(req.body(), nullptr, false);
                if (body.is_discarded() || !body.is_object()) {
                    return jsonResponse(req, http::status::bad_request,
                                        json{{"error", "Invalid request body"}}, ver);
                }
                auto updated = m_store.updateMediaSession(sessionId, body);
                if (!updated) {
                    return jsonResponse(req, http::status::not_found,
                                        json{{"error", "MediaSession not found"}}, ver);
                }
                m_store.appendAuditLog(
                    principal->id, principal->kindString(), "session.update", sessionId, 200);
                return jsonResponse(req, http::status::ok, *updated, ver);
            }
            if (method == http::verb::delete_) {
                if (!principal->hasScope("sessions:write")) {
                    return forbiddenResponse(req, ver, "sessions:write");
                }
                const std::string ep = resolveMediaHubEndpoint(sessionId, false);
                if (!ep.empty()) {
                    auto stub = mediaHubStub(ep);
                    grpc::ClientContext ctx;
                    framedag::SimpleReply rep;
                    stub->DestroyMediaSession(&ctx, framedag::Empty{}, &rep);
                }
                m_store.deleteMediaSession(sessionId);
                m_store.appendAuditLog(
                    principal->id, principal->kindString(), "session.delete", sessionId, 200);
                return textResponse(req, http::status::ok, "MediaSession deleted", ver);
            }
        }

        // POST /v1/sessions/:session/tokens -> Standard Ed25519 MediaSession JWT
        if (parts.size() == 4 && parts[3] == "tokens" && method == http::verb::post) {
            if (!principal->hasScope("tokens:create")) {
                return forbiddenResponse(req, ver, "tokens:create");
            }
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.contains("user") || !body["user"].is_string() ||
                body["user"].get<std::string>().empty()) {
                return jsonResponse(req, http::status::bad_request,
                                    json{{"error", "user is required"}}, ver);
            }
            const std::string user = body["user"].get<std::string>();
            const std::string role = body.value("role", "presenter");
            bool roleValid = false;
            bool canPub = true;
            bool canSub = true;
            if (session->contains("roles") && (*session)["roles"].is_array()) {
                for (const auto& r : (*session)["roles"]) {
                    if (r.is_object() && r.value("role", "") == role) {
                        roleValid = true;
                        if (r.contains("publish") && r["publish"].is_object()) {
                            canPub = r["publish"].value("audio", false) || r["publish"].value("video", false);
                        }
                        if (r.contains("subscribe") && r["subscribe"].is_object()) {
                            canSub = r["subscribe"].value("audio", false) || r["subscribe"].value("video", false);
                        }
                        break;
                    }
                }
            }
            if (!roleValid) {
                return jsonResponse(req, http::status::bad_request,
                                    json{{"error", "Invalid role for session"}}, ver);
            }

            bool secure = false;
            const json pref = body.contains("preference") ? body["preference"] : json::object();
            const std::string host = resolvePortalHost(sessionId, pref, secure);

            const int64_t now = nowSec();
            const int64_t exp = now + m_config.sessionTokenTtlSec;
            const std::string jti = "tok_" + framedag_auth::randomHex(8);

            ConsumedTokenRecord rec;
            rec.jti = jti;
            rec.sessionId = sessionId;
            rec.user = user;
            rec.role = role;
            rec.host = host;
            rec.secure = secure;
            rec.expiresAtSec = exp;
            if (!m_store.registerTokenJti(rec)) {
                return jsonResponse(req, http::status::internal_server_error,
                                    json{{"error", "Failed to register token"}}, ver);
            }

            json claims = {
                {"iss", m_config.issuer},
                {"sub", user},
                {"jti", jti},
                {"iat", now},
                {"nbf", now},
                {"exp", exp},
                {"video", {{"session", sessionId},
                           {"role", role},
                           {"sessionJoin", true},
                           {"canPublish", canPub},
                           {"canSubscribe", canSub}}},
                {"framedag", {{"host", host}, {"secure", secure}}},
            };
            const std::string sessionJwt = framedag_auth::signJwtEd25519(claims, m_signingKey);
            framedag_base::MetricsRegistry::instance().incrementCounter(
                "framedag_mgmt_tokens_issued_total", 1.0, "Total session access tokens issued");
            m_store.appendAuditLog(
                principal->id, principal->kindString(), "token.create", sessionId + ":" + user, 200);
            return textResponse(req, http::status::ok, sessionJwt, ver);
        }

        // Scope guard for session OAM proxy routes
        if (parts.size() >= 4) {
            const bool isRead = (method == http::verb::get);
            if (isRead) {
                if (!principal->hasScope("sessions:read") && !principal->hasScope("endpoints:manage")) {
                    return forbiddenResponse(req, ver, "sessions:read");
                }
            } else {
                if (!principal->hasScope("endpoints:manage")) {
                    return forbiddenResponse(req, ver, "endpoints:manage");
                }
            }
        }

        // /v1/sessions/:session/endpoints[/:pid]
        if (parts.size() >= 4 && parts[3] == "endpoints") {
            const std::string ep = resolveMediaHubEndpoint(sessionId, false);
            if (ep.empty()) {
                return jsonResponse(req, http::status::service_unavailable,
                                    json{{"error", "MediaHub agent unavailable"}}, ver);
            }
            auto stub = mediaHubStub(ep);

            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                framedag::media_hub::EndpointsReply rep;
                auto st = stub->GetEndpoints(&ctx, framedag::Empty{}, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& p : rep.result()) {
                    arr.push_back(endpointToJson(p));
                }
                return jsonResponse(req, http::status::ok, arr, ver);
            }

            if (parts.size() == 5) {
                const std::string& pid = parts[4];
                if (method == http::verb::get) {
                    grpc::ClientContext ctx;
                    framedag::media_hub::EndpointsReply rep;
                    auto st = stub->GetEndpoints(&ctx, framedag::Empty{}, &rep);
                    if (!st.ok()) {
                        return jsonResponse(req, http::status::internal_server_error,
                                            json{{"error", st.error_message()}}, ver);
                    }
                    for (const auto& p : rep.result()) {
                        if (p.id() == pid) {
                            return jsonResponse(req, http::status::ok, endpointToJson(p), ver);
                        }
                    }
                    return jsonResponse(req, http::status::not_found,
                                        json{{"error", "Endpoint not found"}}, ver);
                }
                if (method == http::verb::patch) {
                    grpc::ClientContext ctx;
                    framedag::media_hub::UpdateEndpointRequest greq;
                    greq.set_endpointid(pid);
                    greq.set_jsonpatch(req.body());
                    framedag::media_hub::Endpoint rep;
                    auto st = stub->ControlEndpoint(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(
                            req,
                            st.error_code() == grpc::StatusCode::NOT_FOUND
                                ? http::status::not_found
                                : http::status::internal_server_error,
                            json{{"error", st.error_message()}}, ver);
                    }
                    m_store.appendAuditLog(
                        principal->id, principal->kindString(), "endpoint.patch", sessionId + "/" + pid, 200);
                    return jsonResponse(req, http::status::ok, endpointToJson(rep), ver);
                }
                if (method == http::verb::delete_) {
                    grpc::ClientContext ctx;
                    framedag::IdRequest greq;
                    greq.set_id(pid);
                    framedag::media_hub::Endpoint rep;
                    auto st = stub->DropEndpoint(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(
                            req,
                            st.error_code() == grpc::StatusCode::NOT_FOUND
                                ? http::status::not_found
                                : http::status::internal_server_error,
                            json{{"error", st.error_message()}}, ver);
                    }
                    m_store.appendAuditLog(
                        principal->id, principal->kindString(), "endpoint.drop", sessionId + "/" + pid, 200);
                    return textResponse(req, http::status::ok, "Endpoint dropped", ver);
                }
            }
        }

        // /v1/sessions/:session/media-streams[/:sid]
        if (parts.size() >= 4 && parts[3] == "media-streams") {
            const std::string ep = resolveMediaHubEndpoint(sessionId, false);
            if (ep.empty()) {
                return jsonResponse(req, http::status::service_unavailable,
                                    json{{"error", "MediaHub agent unavailable"}}, ver);
            }
            auto stub = mediaHubStub(ep);

            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                framedag::media_hub::MediaStreamsReply rep;
                auto st = stub->GetMediaStreams(&ctx, framedag::Empty{}, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& s : rep.result()) {
                    arr.push_back(mediaStreamToJson(s));
                }
                return jsonResponse(req, http::status::ok, arr, ver);
            }

            if (parts.size() == 5) {
                const std::string& sid = parts[4];
                if (method == http::verb::get) {
                    grpc::ClientContext ctx;
                    framedag::IdRequest greq;
                    greq.set_id(sid);
                    framedag::media_hub::MediaStream rep;
                    auto st = stub->GetMediaStreamInfo(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(
                            req,
                            st.error_code() == grpc::StatusCode::NOT_FOUND
                                ? http::status::not_found
                                : http::status::internal_server_error,
                            json{{"error", st.error_message()}}, ver);
                    }
                    return jsonResponse(req, http::status::ok, mediaStreamToJson(rep), ver);
                }
                if (method == http::verb::patch) {
                    auto ops = json::parse(req.body(), nullptr, false);
                    grpc::ClientContext ctx;
                    framedag::media_hub::ManageControlRequest greq;
                    greq.set_id(sid);
                    if (!ops.is_discarded() && ops.is_array()) {
                        for (const auto& op : ops) {
                            greq.add_commands(op.dump());
                        }
                    } else {
                        greq.add_commands(req.body());
                    }
                    framedag::media_hub::MediaStream rep;
                    auto st = stub->ControlMediaStream(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(
                            req,
                            st.error_code() == grpc::StatusCode::NOT_FOUND
                                ? http::status::not_found
                                : http::status::internal_server_error,
                            json{{"error", st.error_message()}}, ver);
                    }
                    return jsonResponse(req, http::status::ok, mediaStreamToJson(rep), ver);
                }
                if (method == http::verb::delete_) {
                    grpc::ClientContext ctx;
                    framedag::IdRequest greq;
                    greq.set_id(sid);
                    framedag::SimpleReply rep;
                    auto st = stub->DeleteMediaStream(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(req, http::status::internal_server_error,
                                            json{{"error", st.error_message()}}, ver);
                    }
                    return textResponse(req, http::status::ok, "MediaStream deleted", ver);
                }
            }
        }

        // /v1/sessions/:session/{recordings|streaming-outs|analytics|platform-sources}[/:id]
        if (parts.size() >= 4 &&
            (parts[3] == "recordings" || parts[3] == "streaming-outs" ||
             parts[3] == "analytics" || parts[3] == "platform-sources")) {
            const std::string ep = resolveMediaHubEndpoint(sessionId, true);
            if (ep.empty()) {
                return jsonResponse(req, http::status::service_unavailable,
                                    json{{"error", "MediaHub agent unavailable"}}, ver);
            }
            auto stub = mediaHubStub(ep);
            const std::string subType = (parts[3] == "recordings") ? "recording"
                                        : (parts[3] == "streaming-outs" ? "streaming"
                                        : (parts[3] == "platform-sources" ? "platform" : "analytics"));

            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                framedag::media_hub::TypeRequest greq;
                greq.set_type(subType);
                framedag::media_hub::MediaSubscriptionsReply rep;
                auto st = stub->GetMediaSubscriptions(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& s : rep.result()) {
                    json item = {{"id", s.id()}};
                    if (s.has_storage()) item["storage"] = s.storage();
                    if (s.has_url()) item["url"] = s.url();
                    if (s.has_analytics()) item["analytics"] = s.analytics();
                    if (s.has_platform()) {
                        item["platformStreamId"] = s.platform().platform_stream_id();
                        item["agentId"] = s.platform().agent_id();
                        item["status"] = s.platform().status();
                        item["fromMediaStreamId"] = s.platform().from_media_stream_id();
                    }
                    arr.push_back(std::move(item));
                }
                return jsonResponse(req, http::status::ok, arr, ver);
            }
            if (parts.size() == 4 && method == http::verb::post) {
                auto body = json::parse(req.body(), nullptr, false);
                if (body.is_discarded() || !body.is_object()) {
                    return jsonResponse(req, http::status::bad_request, json{{"error", "Invalid JSON"}}, ver);
                }
                grpc::ClientContext ctx;
                framedag::media_hub::ServerMediaSubscriptionRequest greq;
                greq.set_sessionid(sessionId);
                auto* info = greq.mutable_subinfo();
                info->set_type(subType);
                if (body.contains("media") && body["media"].is_object()) {
                    const auto& m = body["media"];
                    if (m.contains("audio") && m["audio"].is_object()) {
                        info->mutable_media()->mutable_audio()->set_from(m["audio"].value("from", ""));
                    }
                    if (m.contains("video") && m["video"].is_object()) {
                        info->mutable_media()->mutable_video()->set_from(m["video"].value("from", ""));
                    }
                }
                if (body.contains("url") && body["url"].is_string()) {
                    info->mutable_connection()->set_url(body["url"].get<std::string>());
                }
                if (body.contains("container") && body["container"].is_string()) {
                    info->mutable_connection()->set_container(body["container"].get<std::string>());
                }
                if (body.contains("algorithm") && body["algorithm"].is_string()) {
                    info->mutable_connection()->set_protocol(body["algorithm"].get<std::string>());
                } else if (body.contains("protocol") && body["protocol"].is_string()) {
                    info->mutable_connection()->set_protocol(body["protocol"].get<std::string>());
                }
                if (body.contains("platformStreamId") && body["platformStreamId"].is_string()) {
                    info->set_platform_stream_id(body["platformStreamId"].get<std::string>());
                } else if (body.contains("id") && body["id"].is_string()) {
                    info->set_platform_stream_id(body["id"].get<std::string>());
                }
                if (body.contains("targetAgentId") && body["targetAgentId"].is_string()) {
                    info->set_agent_id(body["targetAgentId"].get<std::string>());
                } else if (body.contains("agentId") && body["agentId"].is_string()) {
                    info->set_agent_id(body["agentId"].get<std::string>());
                }
                if (body.contains("generation") && body["generation"].is_number_unsigned()) {
                    info->set_generation(body["generation"].get<uint64_t>());
                } else if (body.contains("generation") && body["generation"].is_number_integer()) {
                    info->set_generation(static_cast<uint64_t>(body["generation"].get<int64_t>()));
                }
                if (body.contains("options") && body["options"].is_object()) {
                    info->set_options_json(body["options"].dump());
                } else if (body.contains("optionsJson") && body["optionsJson"].is_string()) {
                    info->set_options_json(body["optionsJson"].get<std::string>());
                }
                framedag::media_hub::MediaSubscription rep;
                auto st = stub->AddServerSideMediaSubscription(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json item = {{"id", rep.id()}, {"type", subType}};
                if (rep.has_storage()) item["storage"] = rep.storage();
                if (rep.has_url()) item["url"] = rep.url();
                if (rep.has_analytics()) item["analytics"] = rep.analytics();
                if (rep.has_platform()) {
                    item["platformStreamId"] = rep.platform().platform_stream_id();
                    item["agentId"] = rep.platform().agent_id();
                    item["status"] = rep.platform().status();
                    item["fromMediaStreamId"] = rep.platform().from_media_stream_id();
                }
                return jsonResponse(req, http::status::ok, item, ver);
            }
            if (parts.size() == 5 && method == http::verb::get) {
                grpc::ClientContext ctx;
                framedag::IdRequest greq;
                greq.set_id(parts[4]);
                framedag::media_hub::MediaSubscription rep;
                auto st = stub->GetMediaSubscriptionInfo(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(req,
                                        st.error_code() == grpc::StatusCode::NOT_FOUND
                                            ? http::status::not_found
                                            : http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json item = {{"id", rep.id()}, {"type", subType}};
                if (rep.has_storage()) item["storage"] = rep.storage();
                if (rep.has_url()) item["url"] = rep.url();
                if (rep.has_analytics()) item["analytics"] = rep.analytics();
                if (rep.has_platform()) {
                    item["platformStreamId"] = rep.platform().platform_stream_id();
                    item["agentId"] = rep.platform().agent_id();
                    item["status"] = rep.platform().status();
                    item["fromMediaStreamId"] = rep.platform().from_media_stream_id();
                }
                return jsonResponse(req, http::status::ok, item, ver);
            }
            if (parts.size() == 5 && method == http::verb::delete_) {
                grpc::ClientContext ctx;
                framedag::media_hub::TypeRequest greq;
                greq.set_type(subType);
                greq.set_id(parts[4]);
                framedag::SimpleReply rep;
                auto st = stub->DeleteMediaSubscription(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return textResponse(req, http::status::ok, "MediaSubscription deleted", ver);
            }
        }

        // /v1/sessions/:session/streaming-ins
        if (parts.size() == 4 && parts[3] == "streaming-ins" && method == http::verb::post) {
            const std::string ep = resolveMediaHubEndpoint(sessionId, true);
            if (ep.empty()) {
                return jsonResponse(req, http::status::service_unavailable,
                                    json{{"error", "MediaHub agent unavailable"}}, ver);
            }
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.is_object() || !body.contains("url")) {
                return jsonResponse(req, http::status::bad_request, json{{"error", "url required"}}, ver);
            }
            grpc::ClientContext ctx;
            framedag::media_hub::MediaStreamingInRequest greq;
            greq.set_sessionid(sessionId);
            greq.mutable_pubinfo()->set_type("streaming");
            greq.mutable_pubinfo()->mutable_connection()->set_url(body["url"].get<std::string>());
            if (body.contains("transportProtocol") && body["transportProtocol"].is_string()) {
                greq.mutable_pubinfo()->mutable_connection()->set_transportprotocol(
                    body["transportProtocol"].get<std::string>());
            }
            greq.mutable_pubinfo()->mutable_media()->mutable_audio()->set_codec("opus_48000_2");
            greq.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("h264");
            framedag::media_hub::MediaStream rep;
            auto st = mediaHubStub(ep)->AddMediaStreamingIn(&ctx, greq, &rep);
            if (!st.ok()) {
                return jsonResponse(req, http::status::internal_server_error,
                                    json{{"error", st.error_message()}}, ver);
            }
            return jsonResponse(req, http::status::ok, mediaStreamToJson(rep), ver);
        }

        // /v1/sessions/:session/sipcalls[/:id]
        if (parts.size() >= 4 && parts[3] == "sipcalls") {
            const std::string ep = resolveMediaHubEndpoint(sessionId, true);
            if (ep.empty()) {
                return jsonResponse(req, http::status::service_unavailable,
                                    json{{"error", "MediaHub agent unavailable"}}, ver);
            }
            auto stub = mediaHubStub(ep);
            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                framedag::media_hub::SipCallsReply rep;
                auto st = stub->GetSipCalls(&ctx, framedag::Empty{}, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& c : rep.result()) {
                    arr.push_back({{"id", c.id()}, {"peer", c.peer()}, {"type", c.type()}, {"input", c.input()}});
                }
                return jsonResponse(req, http::status::ok, arr, ver);
            }
            if (parts.size() == 4 && method == http::verb::post) {
                auto body = json::parse(req.body(), nullptr, false);
                if (body.is_discarded() || !body.is_object() || !body.contains("peer")) {
                    return jsonResponse(req, http::status::bad_request, json{{"error", "peer required"}}, ver);
                }
                grpc::ClientContext ctx;
                framedag::media_hub::MakeSipCallRequest greq;
                greq.set_peer(body["peer"].get<std::string>());
                greq.mutable_mediain()->set_audio(true);
                greq.mutable_mediain()->set_video(true);
                framedag::media_hub::SipCall rep;
                auto st = stub->makeSipCall(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return jsonResponse(req, http::status::ok,
                                    json{{"id", rep.id()}, {"peer", rep.peer()}, {"type", rep.type()}, {"input", rep.input()}}, ver);
            }
            if (parts.size() == 5 && method == http::verb::delete_) {
                grpc::ClientContext ctx;
                framedag::IdRequest greq;
                greq.set_id(parts[4]);
                framedag::SimpleReply rep;
                auto st = stub->endSipCall(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return textResponse(req, http::status::ok, "SIP call ended", ver);
            }
        }

        // /v1/sessions/:session/cascades[/:id]
        if (parts.size() >= 4 && parts[3] == "cascades") {
            const std::string ep = resolveMediaHubEndpoint(sessionId, true);
            if (ep.empty()) {
                return jsonResponse(req, http::status::service_unavailable,
                                    json{{"error", "MediaHub agent unavailable"}}, ver);
            }
            auto stub = mediaHubStub(ep);
            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                framedag::media_hub::CascadesReply rep;
                auto st = stub->GetCascades(&ctx, framedag::Empty{}, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& c : rep.result()) {
                    arr.push_back({{"id", c.id()},
                                   {"remoteMediaHubAddress", c.remotemediahubaddress()},
                                   {"remoteMediaStreamId", c.remotemediastreamid()},
                                   {"localMediaStreamId", c.localmediastreamid()},
                                   {"status", c.status()}});
                }
                return jsonResponse(req, http::status::ok, arr, ver);
            }
            if (parts.size() == 4 && method == http::verb::post) {
                auto body = json::parse(req.body(), nullptr, false);
                if (body.is_discarded() || !body.is_object()) {
                    return jsonResponse(req, http::status::bad_request, json{{"error", "Invalid JSON"}}, ver);
                }
                grpc::ClientContext ctx;
                framedag::media_hub::CascadeRequest greq;
                greq.set_remotemediahubaddress(body.value("remoteMediaHubAddress", ""));
                greq.set_remotesessionid(body.value("remoteSessionId", sessionId));
                greq.set_remotemediastreamid(body.value("remoteMediaStreamId", ""));
                greq.set_usetls(body.value("useTls", false));
                greq.set_tlscafile(body.value("tlsCaFile", ""));
                framedag::media_hub::CascadeInfo rep;
                auto st = stub->StartCascade(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return jsonResponse(req, http::status::ok,
                                    json{{"id", rep.id()},
                                         {"remoteMediaHubAddress", rep.remotemediahubaddress()},
                                         {"remoteMediaStreamId", rep.remotemediastreamid()},
                                         {"localMediaStreamId", rep.localmediastreamid()},
                                         {"status", rep.status()}}, ver);
            }
            if (parts.size() == 5 && method == http::verb::delete_) {
                grpc::ClientContext ctx;
                framedag::IdRequest greq;
                greq.set_id(parts[4]);
                framedag::SimpleReply rep;
                auto st = stub->StopCascade(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(req, http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return textResponse(req, http::status::ok, "Cascade stopped", ver);
            }
        }
    }

    return jsonResponse(req, http::status::not_found, json{{"error", "not found"}}, ver);
}

} // namespace framedag_mgmt

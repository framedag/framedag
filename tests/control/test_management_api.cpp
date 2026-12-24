// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <charconv>
#include <memory>
#include <string>
#include <string_view>

#include <asio/ip/tcp.hpp>
#include <asio/read.hpp>
#include <asio/read_until.hpp>
#include <asio/streambuf.hpp>
#include <asio/write.hpp>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "ClusterManagerService.h"
#include "MediaHubService.h"
#include <Crypto.h>
#include <Jwt.h>
#include "ManagementApiServer.h"
#include "ManagementStore.h"
#include "../support/TestNet.h"

namespace {

using json = nlohmann::json;

framedag_test::HttpResponseData doHttpRequest(
    uint16_t port,
    std::string_view method,
    const std::string& target,
    const std::string& body = "",
    const std::string& authHeader = "")
{
    std::vector<std::pair<std::string, std::string>> headers;
    headers.emplace_back("Content-Type", "application/json");
    if (!authHeader.empty()) {
        headers.emplace_back("Authorization", authHeader);
    }
    return framedag_test::httpRequest(port, method, target, body, headers);
}

} // namespace

struct RawHttpResponse {
    int status = 0;
    std::string body;
};

std::string toHexChunkLength(size_t length)
{
    char buf[32]{};
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), length, 16);
    if (ec != std::errc{}) {
        return "0";
    }
    return std::string(buf, static_cast<size_t>(ptr - buf));
}

RawHttpResponse readRawHttpResponse(asio::ip::tcp::socket& socket)
{
    asio::streambuf buffer;
    asio::read_until(socket, buffer, "\r\n\r\n");
    std::istream stream(&buffer);
    std::string statusLine;
    std::getline(stream, statusLine);
    if (!statusLine.empty() && statusLine.back() == '\r') {
        statusLine.pop_back();
    }
    RawHttpResponse out;
    const size_t statusPos = statusLine.find(' ');
    if (statusPos != std::string::npos) {
        const std::string_view rest(statusLine.data() + statusPos + 1,
                                    statusLine.size() - statusPos - 1);
        int code = 0;
        const auto [ptr, ec] = std::from_chars(rest.data(), rest.data() + rest.size(), code);
        if (ec == std::errc{}) {
            out.status = code;
        }
    }
    size_t contentLength = 0;
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            break;
        }
        const size_t colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        std::string_view name(line.data(), colon);
        if (name.size() == 14) {
            bool match = true;
            constexpr std::string_view kContentLength = "content-length";
            for (size_t i = 0; i < name.size(); ++i) {
                const unsigned char c = static_cast<unsigned char>(name[i]);
                const char lower = static_cast<char>((c >= 'A' && c <= 'Z') ? c + 32 : c);
                if (lower != kContentLength[i]) {
                    match = false;
                    break;
                }
            }
            if (match) {
                std::string_view value(line.data() + colon + 1, line.size() - colon - 1);
                while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
                    value.remove_prefix(1);
                }
                size_t parsed = 0;
                const auto [ptr, ec] =
                    std::from_chars(value.data(), value.data() + value.size(), parsed);
                if (ec == std::errc{}) {
                    contentLength = parsed;
                }
            }
        }
    }
    const size_t buffered = buffer.size();
    out.body.resize(buffered);
    if (buffered > 0) {
        stream.read(out.body.data(), static_cast<std::streamsize>(buffered));
        out.body.resize(static_cast<size_t>(stream.gcount()));
    }
    if (out.body.size() < contentLength) {
        const size_t missing = contentLength - out.body.size();
        const size_t oldSize = out.body.size();
        out.body.resize(contentLength);
        asio::read(socket, asio::buffer(out.body.data() + oldSize, missing));
    } else if (out.body.size() > contentLength) {
        out.body.resize(contentLength);
    }
    return out;
}

TEST(HttpProtocolTest, ChunkedRequestAndKeepAlive)
{
    const auto apiKey = framedag_auth::generateApiKey("chunk");
    framedag_mgmt::ManagementApiConfig cfg;
    cfg.httpIp = "127.0.0.1";
    cfg.httpPort = 0;
    cfg.dbPath = ":memory:";
    cfg.bootstrapAdminPassword = "TestPassword!23";
    cfg.bootstrapApiKey = apiKey.fullKey;
    cfg.internalToken = "chunk-internal-token";
    framedag_mgmt::ManagementApiServer server(cfg);
    ASSERT_TRUE(server.start());
    const uint16_t port = server.listeningPort();
    ASSERT_GT(port, 0u);

    asio::io_context ioc;
    asio::ip::tcp::socket socket(ioc);
    socket.connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port));

    const std::string body = R"({"name":"ChunkedKeepAlive"})";
    const std::string_view part1(body.data(), 12);
    const std::string_view part2(body.data() + 12, body.size() - 12);
    std::string request =
        "POST /v1/sessions HTTP/1.1\r\n"
        "Host: 127.0.0.1:" + std::to_string(port) + "\r\n"
        "Authorization: Bearer " + apiKey.fullKey + "\r\n"
        "Content-Type: application/json\r\n"
        "Transfer-Encoding: chunked\r\n"
        "Connection: keep-alive\r\n\r\n";
    request += toHexChunkLength(part1.size()) + "\r\n";
    request.append(part1);
    request += "\r\n";
    request += toHexChunkLength(part2.size()) + "\r\n";
    request.append(part2);
    request += "\r\n0\r\n\r\n";
    asio::write(socket, asio::buffer(request));

    const RawHttpResponse first = readRawHttpResponse(socket);
    ASSERT_EQ(first.status, 200);
    const auto created = json::parse(first.body);
    EXPECT_EQ(created.value("name", ""), "ChunkedKeepAlive");

    const std::string secondRequest =
        "GET /health HTTP/1.1\r\n"
        "Host: 127.0.0.1:" + std::to_string(port) + "\r\n"
        "Connection: close\r\n\r\n";
    asio::write(socket, asio::buffer(secondRequest));
    const RawHttpResponse second = readRawHttpResponse(socket);
    EXPECT_EQ(second.status, 200);
    EXPECT_NE(second.body.find("ok"), std::string::npos);
    server.stop();
}

TEST(ManagementStoreAndAuthTest, ApiKeyScryptAndOneTimeJwtJti)
{
    auto gen = framedag_auth::generateApiKey();
    ASSERT_TRUE(framedag_auth::isApiKeyFormat(gen.fullKey));

    framedag_mgmt::ManagementStore store;
    ASSERT_TRUE(store.open(":memory:"));
    ASSERT_TRUE(store.ensureAdminUser("admin", "TestPass123!").has_value());

    auto session = store.createMediaSession("usr_1", "Test MediaSession");
    ASSERT_TRUE(session.has_value());
    const std::string sessionId = (*session)["_id"].get<std::string>();

    framedag_mgmt::ConsumedTokenRecord rec;
    rec.jti = "tok_test_1";
    rec.sessionId = sessionId;
    rec.user = "alice";
    rec.role = "presenter";
    rec.host = "127.0.0.1:8080";
    rec.expiresAtSec = 4102444800LL;
    ASSERT_TRUE(store.registerTokenJti(rec));

    // One-time consume succeeds once and fails on replay.
    EXPECT_TRUE(store.consumeTokenJti("tok_test_1", 1000).has_value());
    EXPECT_FALSE(store.consumeTokenJti("tok_test_1", 1000).has_value());
    store.close();
}

TEST(ManagementApiTest, HttpRestAndOamProxyToMediaHub)
{
    // 1. ClusterManager
    framedag_cluster::ClusterManagerConfig cmCfg;
    framedag_cluster::ClusterManagerService cmSvc(cmCfg);
    int cmPort = 0;
    grpc::ServerBuilder cmB;
    cmB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &cmPort);
    cmB.RegisterService(&cmSvc);
    auto cmServer = cmB.BuildAndStart();
    ASSERT_NE(cmServer, nullptr);

    // 2. MediaHub
    framedag_media_hub::MediaHubConfig confCfg;
    confCfg.clusterManagerAddress = "127.0.0.1:" + std::to_string(cmPort);
    framedag_media_hub::MediaHubService confSvc(confCfg);
    int confPort = 0;
    grpc::ServerBuilder cB;
    cB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &confPort);
    cB.RegisterService(&confSvc);
    auto confServer = cB.BuildAndStart();
    ASSERT_NE(confServer, nullptr);

    // 3. ManagementApiServer on ephemeral port + in-memory SQLite
    const auto bootstrapKey = framedag_auth::generateApiKey("testmgmt");
    framedag_mgmt::ManagementApiConfig apiCfg;
    apiCfg.httpIp = "127.0.0.1";
    apiCfg.httpPort = 0;
    apiCfg.dbPath = ":memory:";
    apiCfg.clusterManagerAddress = "127.0.0.1:" + std::to_string(cmPort);
    apiCfg.bootstrapAdminPassword = "TestPassword!23";
    apiCfg.bootstrapApiKey = bootstrapKey.fullKey;
    apiCfg.internalToken = "test-internal-token";
    framedag_mgmt::ManagementApiServer apiServer(apiCfg);
    ASSERT_TRUE(apiServer.start());
    const uint16_t port = apiServer.listeningPort();
    ASSERT_GT(port, 0);

    const std::string auth = "Bearer " + bootstrapKey.fullKey;

    // Health check (public)
    auto health = doHttpRequest(port, "GET", "/health");
    EXPECT_EQ(health.status, 200);

    // Unauthenticated request rejected with 401 + WWW-Authenticate: Bearer
    auto unauth = doHttpRequest(port, "GET", "/v1/sessions");
    EXPECT_EQ(unauth.status, 401);
    EXPECT_FALSE(unauth.header("WWW-Authenticate").empty());
    EXPECT_NE(unauth.header("WWW-Authenticate").find("Bearer"), std::string::npos);

    // Create session
    auto createRes = doHttpRequest(
        port, "POST", "/v1/sessions", R"({"name":"DemoMediaSession"})", auth);
    ASSERT_EQ(createRes.status, 200);
    auto sessionJson = json::parse(createRes.body);
    const std::string sessionId = sessionJson["_id"].get<std::string>();
    EXPECT_EQ(sessionJson["name"], "DemoMediaSession");

    // List / Get / Update session
    auto listRes = doHttpRequest(port, "GET", "/v1/sessions", "", auth);
    ASSERT_EQ(listRes.status, 200);
    EXPECT_EQ(json::parse(listRes.body).size(), 1u);

    auto getRes = doHttpRequest(port, "GET", "/v1/sessions/" + sessionId, "", auth);
    EXPECT_EQ(getRes.status, 200);

    auto putRes = doHttpRequest(
        port, "PUT", "/v1/sessions/" + sessionId, R"({"name":"UpdatedMediaSession"})", auth);
    ASSERT_EQ(putRes.status, 200);
    EXPECT_EQ(json::parse(putRes.body)["name"], "UpdatedMediaSession");

    // Create Ed25519 MediaSession JWT & verify authenticated one-time consumption
    auto tokRes = doHttpRequest(
        port, "POST", "/v1/sessions/" + sessionId + "/tokens",
        R"({"user":"alice","role":"presenter"})", auth);
    ASSERT_EQ(tokRes.status, 200);
    const std::string sessionJwt = tokRes.body;
    ASSERT_FALSE(sessionJwt.empty());

    auto verifyAnon = doHttpRequest(
        port, "POST", "/internal/tokens/consume",
        json{{"token", sessionJwt}}.dump());
    EXPECT_EQ(verifyAnon.status, 401);

    auto verify1 = doHttpRequest(
        port, "POST", "/internal/tokens/consume",
        json{{"token", sessionJwt}}.dump(), "Bearer test-internal-token");
    ASSERT_EQ(verify1.status, 200);
    EXPECT_EQ(json::parse(verify1.body)["session"], sessionId);

    auto verify2 = doHttpRequest(
        port, "POST", "/internal/tokens/consume",
        json{{"token", sessionJwt}}.dump(), "Bearer test-internal-token");
    EXPECT_EQ(verify2.status, 401);

    // Register MediaHub in ClusterManager for sessionId
    auto cmStub = framedag::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(cmPort),
                            grpc::InsecureChannelCredentials()));
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::JoinInfo req;
        req.set_id("conf-1");
        req.set_purpose("media_hub");
        req.mutable_info()->set_ip("127.0.0.1");
        req.mutable_info()->set_grpcport(confPort);
        req.mutable_info()->set_maxload(1.0);
        req.mutable_info()->set_state(2);
        framedag::cluster_manager::JoinReply rep;
        ASSERT_TRUE(cmStub->Join(&ctx, req, &rep).ok());

        grpc::ClientContext pctx;
        framedag::cluster_manager::TaskRequest preq;
        preq.set_id("conf-1");
        preq.add_tasks(sessionId);
        framedag::SimpleReply prep;
        ASSERT_TRUE(cmStub->PickUpTasks(&pctx, preq, &prep).ok());
    }

    // Join 2 endpoints and publish 1 stream on MediaHub
    auto confStub = framedag::media_hub::MediaHub::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(confPort),
                            grpc::InsecureChannelCredentials()));
    for (const char* pid : {"p1", "p2"}) {
        grpc::ClientContext ctx;
        framedag::media_hub::AttachEndpointRequest req;
        req.set_sessionid(sessionId);
        req.mutable_endpoint()->set_id(pid);
        req.mutable_endpoint()->set_user(pid);
        req.mutable_endpoint()->set_role("presenter");
        framedag::media_hub::AttachEndpointReply rep;
        ASSERT_TRUE(confStub->AttachEndpoint(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionPublish req;
        req.set_endpointid("p1");
        req.set_mediastreamid("s1");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply rep;
        ASSERT_TRUE(confStub->Publish(&ctx, req, &rep).ok());
    }

    // Exercise live HTTP REST -> gRPC -> MediaHub OAM proxy
    auto partsRes = doHttpRequest(
        port, "GET", "/v1/sessions/" + sessionId + "/endpoints", "", auth);
    ASSERT_EQ(partsRes.status, 200);
    EXPECT_EQ(json::parse(partsRes.body).size(), 2u);

    auto patchPartRes = doHttpRequest(
        port, "PATCH", "/v1/sessions/" + sessionId + "/endpoints/p2",
        R"([{"op":"replace","path":"/permission/publish/video","value":false}])", auth);
    ASSERT_EQ(patchPartRes.status, 200);
    EXPECT_FALSE(json::parse(patchPartRes.body)["permission"]["publish"]["video"].get<bool>());

    auto endpointGet = doHttpRequest(
        port, "GET", "/v1/sessions/" + sessionId + "/endpoints/p1", "", auth);
    ASSERT_EQ(endpointGet.status, 200);
    EXPECT_EQ(json::parse(endpointGet.body).value("id", ""), "p1");
    EXPECT_EQ(doHttpRequest(
                  port, "GET", "/v1/sessions/" + sessionId + "/endpoints/missing", "", auth).status,
              404);
    EXPECT_EQ(doHttpRequest(
                  port, "DELETE", "/v1/sessions/" + sessionId + "/endpoints/missing", "", auth).status,
              404);

    auto streamsRes = doHttpRequest(
        port, "GET", "/v1/sessions/" + sessionId + "/media-streams", "", auth);
    ASSERT_EQ(streamsRes.status, 200);
    EXPECT_GE(json::parse(streamsRes.body).size(), 1u);
    auto streamGet = doHttpRequest(
        port, "GET", "/v1/sessions/" + sessionId + "/media-streams/s1", "", auth);
    ASSERT_EQ(streamGet.status, 200);
    EXPECT_EQ(json::parse(streamGet.body).value("id", ""), "s1");
    EXPECT_EQ(doHttpRequest(
                  port, "GET", "/v1/sessions/" + sessionId + "/media-streams/missing", "", auth).status,
              404);
    EXPECT_EQ(doHttpRequest(
                  port, "DELETE", "/v1/sessions/" + sessionId + "/media-streams/missing", "", auth).status,
              200);

    auto patchStreamRes = doHttpRequest(
        port, "PATCH", "/v1/sessions/" + sessionId + "/media-streams/s1",
        R"([{"op":"replace","path":"/media/video/status","value":"inactive"}])", auth);
    ASSERT_EQ(patchStreamRes.status, 200);
    EXPECT_EQ(json::parse(patchStreamRes.body)["media"]["tracks"][0]["status"], "inactive");

    // Server-side mediaSubscription errors and empty lists.
    EXPECT_EQ(doHttpRequest(
                  port, "GET", "/v1/sessions/" + sessionId + "/recordings", "", auth).status,
              200);
    EXPECT_EQ(doHttpRequest(
                  port, "GET", "/v1/sessions/" + sessionId + "/streaming-outs", "", auth).status,
              200);
    EXPECT_EQ(doHttpRequest(
                  port, "GET", "/v1/sessions/" + sessionId + "/analytics", "", auth).status,
              200);
    EXPECT_EQ(doHttpRequest(
                  port, "POST", "/v1/sessions/" + sessionId + "/recordings", "{", auth).status,
              400);
    EXPECT_EQ(doHttpRequest(
                  port, "POST", "/v1/sessions/" + sessionId + "/recordings", R"({"media":{}})", auth).status,
              500);
    EXPECT_EQ(doHttpRequest(
                  port, "POST", "/v1/sessions/" + sessionId + "/streaming-ins", R"({"bad":"body"})", auth).status,
              400);
    EXPECT_EQ(doHttpRequest(
                  port, "POST", "/v1/sessions/" + sessionId + "/streaming-ins",
                  R"({"url":"rtsp://127.0.0.1:554/stream"})", auth).status,
              500);
    EXPECT_EQ(doHttpRequest(
                  port, "GET", "/v1/sessions/" + sessionId + "/sipcalls", "", auth).status,
              200);
    EXPECT_EQ(doHttpRequest(
                  port, "POST", "/v1/sessions/" + sessionId + "/sipcalls", R"({"peer":""})", auth).status,
              500);
    EXPECT_EQ(doHttpRequest(
                  port, "POST", "/v1/sessions/" + sessionId + "/sipcalls", R"({})", auth).status,
              400);
    EXPECT_EQ(doHttpRequest(
                  port, "GET", "/v1/sessions/" + sessionId + "/cascades", "", auth).status,
              200);
    EXPECT_EQ(doHttpRequest(
                  port, "POST", "/v1/sessions/" + sessionId + "/cascades", "{", auth).status,
              400);

    auto dropRes = doHttpRequest(
        port, "DELETE", "/v1/sessions/" + sessionId + "/endpoints/p2", "", auth);
    EXPECT_EQ(dropRes.status, 200);

    auto delMediaSessionRes = doHttpRequest(
        port, "DELETE", "/v1/sessions/" + sessionId, "", auth);
    EXPECT_EQ(delMediaSessionRes.status, 200);

    apiServer.stop();
    confSvc.shutdown();
    confServer->Shutdown();
    cmSvc.shutdown();
    cmServer->Shutdown();
}

TEST(ManagementApiTest, AuthLifecycleApiKeysAuditAndMediaSessionErrors) {
    const auto bootstrapKey = framedag_auth::generateApiKey("authflow");
    framedag_mgmt::ManagementApiConfig cfg;
    cfg.httpIp = "127.0.0.1";
    cfg.httpPort = 0;
    cfg.dbPath = ":memory:";
    cfg.bootstrapAdminPassword = "TestPassword!23";
    cfg.bootstrapApiKey = bootstrapKey.fullKey;
    cfg.internalToken = "internal-test-token";
    framedag_mgmt::ManagementApiServer server(cfg);
    ASSERT_TRUE(server.start());
    const uint16_t port = server.listeningPort();
    ASSERT_GT(port, 0u);

    auto http = [&](std::string_view method,
                    const std::string& target,
                    const std::string& body = "",
                    const std::vector<std::pair<std::string, std::string>>& headers = {}) {
        std::vector<std::pair<std::string, std::string>> all;
        all.emplace_back("Content-Type", "application/json");
        all.insert(all.end(), headers.begin(), headers.end());
        return framedag_test::httpRequest(port, method, target, body, all);
    };
    auto bearer = [](const std::string& token) {
        return std::vector<std::pair<std::string, std::string>>{{"Authorization", "Bearer " + token}};
    };
    auto refreshCookieValue = [](const std::string& setCookie) {
        const size_t start = setCookie.find("framedag_refresh=");
        if (start == std::string::npos) return std::string{};
        const size_t valueStart = start + std::string("framedag_refresh=").size();
        const size_t end = setCookie.find(';', valueStart);
        return setCookie.substr(valueStart, end == std::string::npos ? end : end - valueStart);
    };

    // Public auth config and login validation.
    auto authCfg = http("GET", "/v1/auth/config");
    ASSERT_EQ(authCfg.status, 200) << authCfg.body;
    const auto authCfgJson = json::parse(authCfg.body);
    EXPECT_TRUE(authCfgJson.value("localEnabled", false));
    EXPECT_FALSE(authCfgJson["oidc"].value("enabled", true));
    EXPECT_EQ(http("POST", "/v1/auth/login", "{").status, 400);
    EXPECT_EQ(http("POST", "/v1/auth/login", R"({"username":"admin","password":"bad"})").status, 401);
    EXPECT_EQ(http("POST", "/v1/auth/login", R"({"username":"ghost","password":"x"})").status, 401);

    auto login = http("POST", "/v1/auth/login",
                      R"({"username":"admin","password":"TestPassword!23"})");
    ASSERT_EQ(login.status, 200) << login.body;
    auto loginJson = json::parse(login.body);
    const std::string token = loginJson.value("accessToken", "");
    ASSERT_FALSE(token.empty());
    const std::string raw1 = refreshCookieValue(login.header("Set-Cookie"));
    ASSERT_FALSE(raw1.empty());

    auto me = http("GET", "/v1/auth/me", "", bearer(token));
    ASSERT_EQ(me.status, 200) << me.body;
    EXPECT_EQ(json::parse(me.body).value("name", ""), "admin");
    EXPECT_EQ(http("GET", "/v1/auth/me", "", bearer("invalid.jwt.value")).status, 401);

    // Refresh rotation by cookie, body fallback, reuse rejection and logout revocation.
    EXPECT_EQ(http("POST", "/v1/auth/refresh", "{}").status, 401);
    EXPECT_EQ(http("POST", "/v1/auth/refresh", R"({"refreshToken":"dead-token"})").status, 401);
    auto refresh1 = http("POST", "/v1/auth/refresh", "{}",
                         {{"Cookie", "framedag_refresh=" + raw1}});
    ASSERT_EQ(refresh1.status, 200) << refresh1.body;
    const std::string raw2 = refreshCookieValue(refresh1.header("Set-Cookie"));
    ASSERT_FALSE(raw2.empty());
    EXPECT_EQ(http("POST", "/v1/auth/refresh", "{}", {{"Cookie", "framedag_refresh=" + raw1}}).status,
              401);
    auto refresh2 = http("POST", "/v1/auth/refresh",
                         json{{"refreshToken", raw2}}.dump());
    ASSERT_EQ(refresh2.status, 200) << refresh2.body;
    const std::string raw3 = refreshCookieValue(refresh2.header("Set-Cookie"));
    ASSERT_FALSE(raw3.empty());
    auto logout = http("POST", "/v1/auth/logout", "{}", {{"Cookie", "framedag_refresh=" + raw3}});
    EXPECT_EQ(logout.status, 200);
    EXPECT_EQ(http("POST", "/v1/auth/refresh", "{}", {{"Cookie", "framedag_refresh=" + raw3}}).status,
              401);
    EXPECT_EQ(http("POST", "/v1/auth/logout", "{}").status, 200);
    EXPECT_EQ(http("POST", "/v1/auth/oidc/exchange", "{}").status, 404);

    // API key validation, scope enforcement and revocation.
    const auto adminHeaders = bearer(bootstrapKey.fullKey);
    EXPECT_EQ(http("POST", "/v1/api-keys", R"({})", adminHeaders).status, 400);
    EXPECT_EQ(http("POST", "/v1/api-keys", R"({"name":"bad","scopes":[]})", adminHeaders).status,
              400);
    auto keyRes = http("POST", "/v1/api-keys",
                       R"({"name":"readonly","scopes":["sessions:read"],"expiresInSec":3600})",
                       adminHeaders);
    ASSERT_EQ(keyRes.status, 200) << keyRes.body;
    const auto keyJson = json::parse(keyRes.body);
    const std::string limitedKey = keyJson.value("key", "");
    const std::string limitedId = keyJson.value("id", "");
    ASSERT_FALSE(limitedKey.empty());
    ASSERT_FALSE(limitedId.empty());
    EXPECT_EQ(http("GET", "/v1/sessions", "", bearer(limitedKey)).status, 200);
    EXPECT_EQ(http("POST", "/v1/sessions", R"({"name":"no-perm"})", bearer(limitedKey)).status, 403);
    EXPECT_EQ(http("GET", "/v1/api-keys", "", bearer(limitedKey)).status, 403);
    EXPECT_EQ(http("GET", "/v1/audit-logs", "", bearer(limitedKey)).status, 403);
    auto keyList = http("GET", "/v1/api-keys", "", adminHeaders);
    ASSERT_EQ(keyList.status, 200);
    EXPECT_FALSE(json::parse(keyList.body).empty());
    EXPECT_EQ(http("POST", "/v1/api-keys/" + limitedId + "/revoke", "{}", bearer(limitedKey)).status,
              403);
    EXPECT_EQ(http("POST", "/v1/api-keys/" + limitedId + "/revoke", "{}", adminHeaders).status,
              200);
    EXPECT_EQ(http("POST", "/v1/api-keys/" + limitedId + "/revoke", "{}", adminHeaders).status,
              404);
    EXPECT_EQ(http("GET", "/v1/sessions", "", bearer(limitedKey)).status, 401);

    auto key2Res = http("POST", "/v1/api-keys", R"({"name":"deletable"})", adminHeaders);
    ASSERT_EQ(key2Res.status, 200) << key2Res.body;
    const std::string key2Id = json::parse(key2Res.body).value("id", "");
    ASSERT_FALSE(key2Id.empty());
    EXPECT_EQ(http("DELETE", "/v1/api-keys/" + key2Id, "", adminHeaders).status, 200);
    EXPECT_EQ(http("DELETE", "/v1/api-keys/" + key2Id, "", adminHeaders).status, 404);
    EXPECT_EQ(http("GET", "/v1/api-keys/extra/path", "", adminHeaders).status, 404);

    auto audit = http("GET", "/v1/audit-logs?limit=10", "", adminHeaders);
    ASSERT_EQ(audit.status, 200);
    EXPECT_FALSE(json::parse(audit.body).empty());
    EXPECT_EQ(http("GET", "/v2/unknown", "", adminHeaders).status, 404);

    // MediaSession validation, update errors, token role handling and one-time consume.
    EXPECT_EQ(http("POST", "/v1/sessions", "{", adminHeaders).status, 400);
    EXPECT_EQ(http("POST", "/v1/sessions", R"({"name":""})", adminHeaders).status, 400);
    auto sessionRes = http(
        "POST", "/v1/sessions",
        R"({"name":"RoleMediaSession","options":{"roles":[{"role":"presenter","publish":{"audio":true,"video":false},"subscribe":{"audio":false,"video":true}},{"role":"viewer","publish":{"audio":false,"video":false},"subscribe":{"audio":true,"video":true}}]}})",
        adminHeaders);
    ASSERT_EQ(sessionRes.status, 200) << sessionRes.body;
    const std::string sessionId = json::parse(sessionRes.body).value("_id", "");
    ASSERT_FALSE(sessionId.empty());
    EXPECT_EQ(http("GET", "/v1/sessions/" + sessionId, "", adminHeaders).status, 200);
    EXPECT_EQ(http("GET", "/v1/sessions/missing-session", "", adminHeaders).status, 404);
    EXPECT_EQ(http("PUT", "/v1/sessions/" + sessionId, "{", adminHeaders).status, 400);
    auto sessionUpdate = http("PUT", "/v1/sessions/" + sessionId, R"({"name":"RoleMediaSessionUpdated","endpointLimit":8})",
                           adminHeaders);
    ASSERT_EQ(sessionUpdate.status, 200) << sessionUpdate.body;
    EXPECT_EQ(json::parse(sessionUpdate.body).value("name", ""), "RoleMediaSessionUpdated");
    EXPECT_EQ(http("PUT", "/v1/sessions/missing-session", R"({"name":"x"})", adminHeaders).status, 404);

    EXPECT_EQ(http("POST", "/v1/sessions/" + sessionId + "/tokens", "{", adminHeaders).status, 400);
    EXPECT_EQ(http("POST", "/v1/sessions/" + sessionId + "/tokens", R"({"role":"viewer"})", adminHeaders).status,
              400);
    EXPECT_EQ(http("POST", "/v1/sessions/" + sessionId + "/tokens",
                   R"({"user":"alice","role":"unknown-role"})", adminHeaders).status,
              400);
    auto tokenRes = http("POST", "/v1/sessions/" + sessionId + "/tokens",
                         R"({"user":"alice","role":"viewer"})", adminHeaders);
    ASSERT_EQ(tokenRes.status, 200) << tokenRes.body;
    const std::string sessionJwt = tokenRes.body;
    ASSERT_FALSE(sessionJwt.empty());

    auto internalHeaders = std::vector<std::pair<std::string, std::string>>{
        {"Authorization", "Bearer internal-test-token"}};
    EXPECT_EQ(http("POST", "/internal/tokens/consume", "{", internalHeaders).status, 400);
    EXPECT_EQ(http("POST", "/internal/tokens/consume", R"({"token":"unknown-token"})",
                   internalHeaders).status,
              401);
    auto consume = http("POST", "/internal/tokens/consume",
                        json{{"token", sessionJwt}}.dump(), internalHeaders);
    ASSERT_EQ(consume.status, 200) << consume.body;
    EXPECT_EQ(json::parse(consume.body).value("session", ""), sessionId);
    EXPECT_EQ(json::parse(consume.body).value("role", ""), "viewer");
    EXPECT_EQ(http("POST", "/internal/tokens/consume", json{{"token", sessionJwt}}.dump(),
                   internalHeaders).status,
              401);

    // MediaHub-backed routes without a registered mediaHub worker.
    EXPECT_EQ(http("GET", "/v1/sessions/" + sessionId + "/endpoints", "", adminHeaders).status, 503);
    EXPECT_EQ(http("GET", "/v1/sessions/" + sessionId + "/media-streams", "", adminHeaders).status, 503);
    EXPECT_EQ(http("POST", "/v1/sessions/" + sessionId + "/recordings", "{}", adminHeaders).status, 503);
    EXPECT_EQ(http("POST", "/v1/sessions/" + sessionId + "/streaming-ins", R"({"url":"rtsp://x"})",
                   adminHeaders).status,
              503);
    EXPECT_EQ(http("GET", "/v1/sessions/" + sessionId + "/sipcalls", "", adminHeaders).status, 503);
    EXPECT_EQ(http("GET", "/v1/sessions/" + sessionId + "/cascades", "", adminHeaders).status, 503);

    EXPECT_EQ(http("DELETE", "/v1/sessions/" + sessionId, "", adminHeaders).status, 200);
    server.stop();
}

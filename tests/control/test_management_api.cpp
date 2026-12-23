// Copyright (C) <2026> OWT C++20 Refactor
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
#include "ConferenceAgentService.h"
#include <Crypto.h>
#include <Jwt.h>
#include "ManagementApiServer.h"
#include "ManagementStore.h"
#include "../support/TestNet.h"

namespace {

using json = nlohmann::json;

owt_test::HttpResponseData doHttpRequest(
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
    return owt_test::httpRequest(port, method, target, body, headers);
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
    const auto apiKey = owt_auth::generateApiKey("chunk");
    owt_mgmt::ManagementApiConfig cfg;
    cfg.httpIp = "127.0.0.1";
    cfg.httpPort = 0;
    cfg.dbPath = ":memory:";
    cfg.bootstrapAdminPassword = "TestPassword!23";
    cfg.bootstrapApiKey = apiKey.fullKey;
    cfg.internalToken = "chunk-internal-token";
    owt_mgmt::ManagementApiServer server(cfg);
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
        "POST /v1/rooms HTTP/1.1\r\n"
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
    auto gen = owt_auth::generateApiKey();
    ASSERT_TRUE(owt_auth::isApiKeyFormat(gen.fullKey));

    owt_mgmt::ManagementStore store;
    ASSERT_TRUE(store.open(":memory:"));
    ASSERT_TRUE(store.ensureAdminUser("admin", "TestPass123!").has_value());

    auto room = store.createRoom("usr_1", "Test Room");
    ASSERT_TRUE(room.has_value());
    const std::string roomId = (*room)["_id"].get<std::string>();

    owt_mgmt::ConsumedTokenRecord rec;
    rec.jti = "tok_test_1";
    rec.roomId = roomId;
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

TEST(ManagementApiTest, HttpRestAndOamProxyToConferenceAgent)
{
    // 1. ClusterManager
    owt_cluster::ClusterManagerConfig cmCfg;
    owt_cluster::ClusterManagerService cmSvc(cmCfg);
    int cmPort = 0;
    grpc::ServerBuilder cmB;
    cmB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &cmPort);
    cmB.RegisterService(&cmSvc);
    auto cmServer = cmB.BuildAndStart();
    ASSERT_NE(cmServer, nullptr);

    // 2. ConferenceAgent
    owt_conference::ConferenceAgentConfig confCfg;
    confCfg.clusterManagerAddress = "127.0.0.1:" + std::to_string(cmPort);
    owt_conference::ConferenceAgentService confSvc(confCfg);
    int confPort = 0;
    grpc::ServerBuilder cB;
    cB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &confPort);
    cB.RegisterService(&confSvc);
    auto confServer = cB.BuildAndStart();
    ASSERT_NE(confServer, nullptr);

    // 3. ManagementApiServer on ephemeral port + in-memory SQLite
    const auto bootstrapKey = owt_auth::generateApiKey("testmgmt");
    owt_mgmt::ManagementApiConfig apiCfg;
    apiCfg.httpIp = "127.0.0.1";
    apiCfg.httpPort = 0;
    apiCfg.dbPath = ":memory:";
    apiCfg.clusterManagerAddress = "127.0.0.1:" + std::to_string(cmPort);
    apiCfg.bootstrapAdminPassword = "TestPassword!23";
    apiCfg.bootstrapApiKey = bootstrapKey.fullKey;
    apiCfg.internalToken = "test-internal-token";
    owt_mgmt::ManagementApiServer apiServer(apiCfg);
    ASSERT_TRUE(apiServer.start());
    const uint16_t port = apiServer.listeningPort();
    ASSERT_GT(port, 0);

    const std::string auth = "Bearer " + bootstrapKey.fullKey;

    // Health check (public)
    auto health = doHttpRequest(port, "GET", "/health");
    EXPECT_EQ(health.status, 200);

    // Unauthenticated request rejected with 401 + WWW-Authenticate: Bearer
    auto unauth = doHttpRequest(port, "GET", "/v1/rooms");
    EXPECT_EQ(unauth.status, 401);
    EXPECT_FALSE(unauth.header("WWW-Authenticate").empty());
    EXPECT_NE(unauth.header("WWW-Authenticate").find("Bearer"), std::string::npos);

    // Create room
    auto createRes = doHttpRequest(
        port, "POST", "/v1/rooms", R"({"name":"DemoRoom"})", auth);
    ASSERT_EQ(createRes.status, 200);
    auto roomJson = json::parse(createRes.body);
    const std::string roomId = roomJson["_id"].get<std::string>();
    EXPECT_EQ(roomJson["name"], "DemoRoom");

    // List / Get / Update room
    auto listRes = doHttpRequest(port, "GET", "/v1/rooms", "", auth);
    ASSERT_EQ(listRes.status, 200);
    EXPECT_EQ(json::parse(listRes.body).size(), 1u);

    auto getRes = doHttpRequest(port, "GET", "/v1/rooms/" + roomId, "", auth);
    EXPECT_EQ(getRes.status, 200);

    auto putRes = doHttpRequest(
        port, "PUT", "/v1/rooms/" + roomId, R"({"name":"UpdatedRoom"})", auth);
    ASSERT_EQ(putRes.status, 200);
    EXPECT_EQ(json::parse(putRes.body)["name"], "UpdatedRoom");

    // Create Ed25519 Room JWT & verify authenticated one-time consumption
    auto tokRes = doHttpRequest(
        port, "POST", "/v1/rooms/" + roomId + "/tokens",
        R"({"user":"alice","role":"presenter"})", auth);
    ASSERT_EQ(tokRes.status, 200);
    const std::string roomJwt = tokRes.body;
    ASSERT_FALSE(roomJwt.empty());

    auto verifyAnon = doHttpRequest(
        port, "POST", "/internal/tokens/consume",
        json{{"token", roomJwt}}.dump());
    EXPECT_EQ(verifyAnon.status, 401);

    auto verify1 = doHttpRequest(
        port, "POST", "/internal/tokens/consume",
        json{{"token", roomJwt}}.dump(), "Bearer test-internal-token");
    ASSERT_EQ(verify1.status, 200);
    EXPECT_EQ(json::parse(verify1.body)["room"], roomId);

    auto verify2 = doHttpRequest(
        port, "POST", "/internal/tokens/consume",
        json{{"token", roomJwt}}.dump(), "Bearer test-internal-token");
    EXPECT_EQ(verify2.status, 401);

    // Register ConferenceAgent in ClusterManager for roomId
    auto cmStub = owt::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(cmPort),
                            grpc::InsecureChannelCredentials()));
    {
        grpc::ClientContext ctx;
        owt::cluster_manager::JoinInfo req;
        req.set_id("conf-1");
        req.set_purpose("conference");
        req.mutable_info()->set_ip("127.0.0.1");
        req.mutable_info()->set_grpcport(confPort);
        req.mutable_info()->set_maxload(1.0);
        req.mutable_info()->set_state(2);
        owt::cluster_manager::JoinReply rep;
        ASSERT_TRUE(cmStub->Join(&ctx, req, &rep).ok());

        grpc::ClientContext pctx;
        owt::cluster_manager::TaskRequest preq;
        preq.set_id("conf-1");
        preq.add_tasks(roomId);
        owt::SimpleReply prep;
        ASSERT_TRUE(cmStub->PickUpTasks(&pctx, preq, &prep).ok());
    }

    // Join 2 participants and publish 1 stream on ConferenceAgent
    auto confStub = owt::conference_agent::ConferenceAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(confPort),
                            grpc::InsecureChannelCredentials()));
    for (const char* pid : {"p1", "p2"}) {
        grpc::ClientContext ctx;
        owt::conference_agent::JoinRequest req;
        req.set_roomid(roomId);
        req.mutable_participant()->set_id(pid);
        req.mutable_participant()->set_user(pid);
        req.mutable_participant()->set_role("presenter");
        owt::conference_agent::JoinReply rep;
        ASSERT_TRUE(confStub->Join(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        owt::conference_agent::RoomPublish req;
        req.set_participantid("p1");
        req.set_streamid("s1");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        owt::SimpleReply rep;
        ASSERT_TRUE(confStub->Publish(&ctx, req, &rep).ok());
    }

    // Exercise live HTTP REST -> gRPC -> ConferenceAgent OAM proxy
    auto partsRes = doHttpRequest(
        port, "GET", "/v1/rooms/" + roomId + "/participants", "", auth);
    ASSERT_EQ(partsRes.status, 200);
    EXPECT_EQ(json::parse(partsRes.body).size(), 2u);

    auto patchPartRes = doHttpRequest(
        port, "PATCH", "/v1/rooms/" + roomId + "/participants/p2",
        R"([{"op":"replace","path":"/permission/publish/video","value":false}])", auth);
    ASSERT_EQ(patchPartRes.status, 200);
    EXPECT_FALSE(json::parse(patchPartRes.body)["permission"]["publish"]["video"].get<bool>());

    auto streamsRes = doHttpRequest(
        port, "GET", "/v1/rooms/" + roomId + "/streams", "", auth);
    ASSERT_EQ(streamsRes.status, 200);
    EXPECT_GE(json::parse(streamsRes.body).size(), 1u);

    auto patchStreamRes = doHttpRequest(
        port, "PATCH", "/v1/rooms/" + roomId + "/streams/s1",
        R"([{"op":"replace","path":"/media/video/status","value":"inactive"}])", auth);
    ASSERT_EQ(patchStreamRes.status, 200);
    EXPECT_EQ(json::parse(patchStreamRes.body)["media"]["tracks"][0]["status"], "inactive");

    auto dropRes = doHttpRequest(
        port, "DELETE", "/v1/rooms/" + roomId + "/participants/p2", "", auth);
    EXPECT_EQ(dropRes.status, 200);

    auto delRoomRes = doHttpRequest(
        port, "DELETE", "/v1/rooms/" + roomId, "", auth);
    EXPECT_EQ(delRoomRes.status, 200);

    apiServer.stop();
    confSvc.shutdown();
    confServer->Shutdown();
    cmSvc.shutdown();
    cmServer->Shutdown();
}

// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <memory>
#include <string>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "ClusterManagerService.h"
#include "ConferenceAgentService.h"
#include <Crypto.h>
#include <Jwt.h>
#include "ManagementApiServer.h"
#include "ManagementStore.h"

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;
using json = nlohmann::json;

http::response<http::string_body> doHttpRequest(
    uint16_t port,
    http::verb method,
    const std::string& target,
    const std::string& body = "",
    const std::string& authHeader = "")
{
    boost::asio::io_context ioc;
    tcp::socket socket(ioc);
    socket.connect(tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));

    http::request<http::string_body> req{method, target, 11};
    req.set(http::field::host, "127.0.0.1:" + std::to_string(port));
    req.set(http::field::content_type, "application/json");
    if (!authHeader.empty()) {
        req.set(http::field::authorization, authHeader);
    }
    if (!body.empty()) {
        req.body() = body;
        req.prepare_payload();
    }

    http::write(socket, req);
    beast::flat_buffer buffer;
    http::response<http::string_body> res;
    http::read(socket, buffer, res);

    beast::error_code ec;
    socket.shutdown(tcp::socket::shutdown_both, ec);
    return res;
}

} // namespace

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
    auto health = doHttpRequest(port, http::verb::get, "/health");
    EXPECT_EQ(health.result(), http::status::ok);

    // Unauthenticated request rejected with 401 + WWW-Authenticate: Bearer
    auto unauth = doHttpRequest(port, http::verb::get, "/v1/rooms");
    EXPECT_EQ(unauth.result(), http::status::unauthorized);
    ASSERT_NE(unauth.find(http::field::www_authenticate), unauth.end());
    EXPECT_NE(std::string(unauth[http::field::www_authenticate]).find("Bearer"), std::string::npos);

    // Create room
    auto createRes = doHttpRequest(
        port, http::verb::post, "/v1/rooms", R"({"name":"DemoRoom"})", auth);
    ASSERT_EQ(createRes.result(), http::status::ok);
    auto roomJson = json::parse(createRes.body());
    const std::string roomId = roomJson["_id"].get<std::string>();
    EXPECT_EQ(roomJson["name"], "DemoRoom");

    // List / Get / Update room
    auto listRes = doHttpRequest(port, http::verb::get, "/v1/rooms", "", auth);
    ASSERT_EQ(listRes.result(), http::status::ok);
    EXPECT_EQ(json::parse(listRes.body()).size(), 1u);

    auto getRes = doHttpRequest(port, http::verb::get, "/v1/rooms/" + roomId, "", auth);
    EXPECT_EQ(getRes.result(), http::status::ok);

    auto putRes = doHttpRequest(
        port, http::verb::put, "/v1/rooms/" + roomId, R"({"name":"UpdatedRoom"})", auth);
    ASSERT_EQ(putRes.result(), http::status::ok);
    EXPECT_EQ(json::parse(putRes.body())["name"], "UpdatedRoom");

    // Create Ed25519 Room JWT & verify authenticated one-time consumption
    auto tokRes = doHttpRequest(
        port, http::verb::post, "/v1/rooms/" + roomId + "/tokens",
        R"({"user":"alice","role":"presenter"})", auth);
    ASSERT_EQ(tokRes.result(), http::status::ok);
    const std::string roomJwt = tokRes.body();
    ASSERT_FALSE(roomJwt.empty());

    auto verifyAnon = doHttpRequest(
        port, http::verb::post, "/internal/tokens/consume",
        json{{"token", roomJwt}}.dump());
    EXPECT_EQ(verifyAnon.result(), http::status::unauthorized);

    auto verify1 = doHttpRequest(
        port, http::verb::post, "/internal/tokens/consume",
        json{{"token", roomJwt}}.dump(), "Bearer test-internal-token");
    ASSERT_EQ(verify1.result(), http::status::ok);
    EXPECT_EQ(json::parse(verify1.body())["room"], roomId);

    auto verify2 = doHttpRequest(
        port, http::verb::post, "/internal/tokens/consume",
        json{{"token", roomJwt}}.dump(), "Bearer test-internal-token");
    EXPECT_EQ(verify2.result(), http::status::unauthorized);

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
        port, http::verb::get, "/v1/rooms/" + roomId + "/participants", "", auth);
    ASSERT_EQ(partsRes.result(), http::status::ok);
    EXPECT_EQ(json::parse(partsRes.body()).size(), 2u);

    auto patchPartRes = doHttpRequest(
        port, http::verb::patch, "/v1/rooms/" + roomId + "/participants/p2",
        R"([{"op":"replace","path":"/permission/publish/video","value":false}])", auth);
    ASSERT_EQ(patchPartRes.result(), http::status::ok);
    EXPECT_FALSE(json::parse(patchPartRes.body())["permission"]["publish"]["video"].get<bool>());

    auto streamsRes = doHttpRequest(
        port, http::verb::get, "/v1/rooms/" + roomId + "/streams", "", auth);
    ASSERT_EQ(streamsRes.result(), http::status::ok);
    EXPECT_GE(json::parse(streamsRes.body()).size(), 1u);

    auto patchStreamRes = doHttpRequest(
        port, http::verb::patch, "/v1/rooms/" + roomId + "/streams/s1",
        R"([{"op":"replace","path":"/media/video/status","value":"inactive"}])", auth);
    ASSERT_EQ(patchStreamRes.result(), http::status::ok);
    EXPECT_EQ(json::parse(patchStreamRes.body())["media"]["tracks"][0]["status"], "inactive");

    auto dropRes = doHttpRequest(
        port, http::verb::delete_, "/v1/rooms/" + roomId + "/participants/p2", "", auth);
    EXPECT_EQ(dropRes.result(), http::status::ok);

    auto delRoomRes = doHttpRequest(
        port, http::verb::delete_, "/v1/rooms/" + roomId, "", auth);
    EXPECT_EQ(delRoomRes.result(), http::status::ok);

    apiServer.stop();
    confSvc.shutdown();
    confServer->Shutdown();
    cmSvc.shutdown();
    cmServer->Shutdown();
}

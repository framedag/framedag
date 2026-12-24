// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <deque>
#include <memory>
#include <string>
#include <thread>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "ClusterManagerService.h"
#include "ClusterWorkerClient.h"
#include "MediaHubService.h"
#include <Crypto.h>
#include "ManagementApiServer.h"
#include "PortalServer.h"
#include "../support/TestNet.h"

using namespace std::chrono_literals;

namespace {

using json = nlohmann::json;
using WsClient = framedag_test::TestWsClient;

framedag_test::HttpResponseData doHttp(
    uint16_t port,
    std::string_view method,
    const std::string& target,
    const std::string& body = "",
    const std::string& auth = "")
{
    std::vector<std::pair<std::string, std::string>> headers;
    headers.emplace_back("Content-Type", "application/json");
    if (!auth.empty()) {
        headers.emplace_back("Authorization", auth);
    }
    return framedag_test::httpRequest(port, method, target, body, headers);
}

} // namespace

TEST(P1ReliabilityTest, ClusterWorkerHeartbeatAndAutoRejoin)
{
    framedag_cluster::ClusterManagerConfig cmCfg;
    cmCfg.checkAlivePeriodMs = 80;
    cmCfg.checkAliveCount = 2;
    framedag_cluster::ClusterManagerService cmSvc(cmCfg);
    int cmPort = 0;
    grpc::ServerBuilder cmB;
    cmB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &cmPort);
    cmB.RegisterService(&cmSvc);
    auto cmServer = cmB.BuildAndStart();
    ASSERT_NE(cmServer, nullptr);
    const std::string cmAddr = "127.0.0.1:" + std::to_string(cmPort);

    framedag_cluster::ClusterWorkerClient::Config wc;
    wc.clusterManagerAddress = cmAddr;
    wc.workerId = "hb-webrtc-1";
    wc.purpose = "webrtc";
    wc.ip = "127.0.0.1";
    wc.grpcPort = 51001;
    wc.heartbeatIntervalMs = 50;
    wc.loadProvider = []() { return 0.25; };

    framedag_cluster::ClusterWorkerClient worker(wc);
    std::string err;
    ASSERT_TRUE(worker.start(&err)) << err;

    // Wait > 2x eviction timeout; heartbeats must keep worker alive.
    std::this_thread::sleep_for(350ms);

    auto cmStub = framedag::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel(cmAddr, grpc::InsecureChannelCredentials()));
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::ScheduleRequest req;
        req.set_purpose("webrtc");
        req.set_task("t1");
        framedag::cluster_manager::JoinInfo rep;
        ASSERT_TRUE(cmStub->Schedule(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "hb-webrtc-1");
        EXPECT_NEAR(rep.info().load(), 0.25, 0.01);
    }

    // Simulate eviction / restart by calling Quit directly on ClusterManager.
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("hb-webrtc-1");
        framedag::SimpleReply rep;
        ASSERT_TRUE(cmStub->Quit(&ctx, req, &rep).ok());
    }

    // Wait for auto-rejoin via heartbeat failure detection.
    bool rejoined = false;
    for (int i = 0; i < 20; ++i) {
        if (worker.rejoinCount() >= 1) {
            rejoined = true;
            break;
        }
        std::this_thread::sleep_for(25ms);
    }
    EXPECT_TRUE(rejoined);

    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::ScheduleRequest req;
        req.set_purpose("webrtc");
        req.set_task("t2");
        framedag::cluster_manager::JoinInfo rep;
        ASSERT_TRUE(cmStub->Schedule(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "hb-webrtc-1");
    }

    worker.stop();
    cmServer->Shutdown();
}

TEST(P1ReliabilityTest, PortalReloginAndPrometheusMetrics)
{
    framedag_cluster::ClusterManagerConfig cmCfg;
    framedag_cluster::ClusterManagerService cmSvc(cmCfg);
    int cmPort = 0;
    grpc::ServerBuilder cmB;
    cmB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &cmPort);
    cmB.RegisterService(&cmSvc);
    auto cmServer = cmB.BuildAndStart();
    ASSERT_NE(cmServer, nullptr);
    const std::string cmAddr = "127.0.0.1:" + std::to_string(cmPort);

    framedag_media_hub::MediaHubConfig confCfg;
    confCfg.clusterManagerAddress = cmAddr;
    framedag_media_hub::MediaHubService confSvc(confCfg);
    int confPort = 0;
    grpc::ServerBuilder cB;
    cB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &confPort);
    cB.RegisterService(&confSvc);
    auto confServer = cB.BuildAndStart();
    ASSERT_NE(confServer, nullptr);

    auto cmStub = framedag::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel(cmAddr, grpc::InsecureChannelCredentials()));
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::JoinInfo req;
        req.set_id("conf-p1-1");
        req.set_purpose("media_hub");
        req.mutable_info()->set_ip("127.0.0.1");
        req.mutable_info()->set_grpcport(confPort);
        req.mutable_info()->set_maxload(1.0);
        req.mutable_info()->set_state(2);
        framedag::cluster_manager::JoinReply rep;
        ASSERT_TRUE(cmStub->Join(&ctx, req, &rep).ok());
    }

    const auto apiKey = framedag_auth::generateApiKey("testp1");
    framedag_mgmt::ManagementApiConfig apiCfg;
    apiCfg.httpIp = "127.0.0.1";
    apiCfg.httpPort = 0;
    apiCfg.dbPath = ":memory:";
    apiCfg.clusterManagerAddress = cmAddr;
    apiCfg.bootstrapAdminPassword = "TestPassword!23";
    apiCfg.bootstrapApiKey = apiKey.fullKey;
    apiCfg.internalToken = "p1-internal-token";
    framedag_mgmt::ManagementApiServer apiServer(apiCfg);
    ASSERT_TRUE(apiServer.start());
    const uint16_t apiPort = apiServer.listeningPort();

    framedag_portal::PortalConfig portalCfg;
    portalCfg.wsIp = "127.0.0.1";
    portalCfg.wsPort = 0;
    portalCfg.workerId = "portal-p1-1";
    portalCfg.clusterManagerAddress = cmAddr;
    portalCfg.managementApiAddress = "127.0.0.1:" + std::to_string(apiPort);
    portalCfg.internalToken = "p1-internal-token";
    framedag_portal::PortalServer portalServer(portalCfg);
    ASSERT_TRUE(portalServer.start());
    std::string regErr;
    ASSERT_TRUE(portalServer.registerWithCluster(regErr)) << regErr;
    const uint16_t portalPort = portalServer.listeningPort();

    const std::string auth = "Bearer " + apiKey.fullKey;
    auto sessionRes = doHttp(apiPort, "POST", "/v1/sessions", R"({"name":"relogin-session"})", auth);
    ASSERT_EQ(sessionRes.status, 200);
    const std::string sessionId = json::parse(sessionRes.body).value("_id", "");
    ASSERT_FALSE(sessionId.empty());

    auto tokAlice = doHttp(apiPort, "POST", "/v1/sessions/" + sessionId + "/tokens",
                           R"({"user":"alice","role":"presenter"})", auth).body;
    auto tokBob = doHttp(apiPort, "POST", "/v1/sessions/" + sessionId + "/tokens",
                         R"({"user":"bob","role":"presenter"})", auth).body;

    std::string alicePid;
    std::string ticket;
    WsClient bob(portalPort);
    bob.send({{"id", 1}, {"event", "login"}, {"data", {{"token", tokBob}}}});
    ASSERT_EQ(bob.waitForReply(1).value("status", ""), "ok");

    {
        WsClient alice(portalPort);
        alice.send({{"id", 1}, {"event", "login"}, {"data", {{"token", tokAlice}}}});
        auto rep = alice.waitForReply(1);
        ASSERT_EQ(rep.value("status", ""), "ok") << rep.dump();
        alicePid = rep["data"].value("id", "");
        ticket = rep["data"].value("reconnectionTicket", "");
        ASSERT_FALSE(alicePid.empty());
        ASSERT_FALSE(ticket.empty());

        // Check Prometheus metrics on both servers while both clients are connected.
        auto mgmtMetrics = doHttp(apiPort, "GET", "/metrics");
        EXPECT_EQ(mgmtMetrics.status, 200);
        EXPECT_NE(mgmtMetrics.body.find("framedag_mgmt_sessions_created_total"), std::string::npos);
        EXPECT_NE(mgmtMetrics.body.find("framedag_mgmt_tokens_issued_total"), std::string::npos);

        auto portalMetrics = doHttp(portalPort, "GET", "/metrics");
        EXPECT_EQ(portalMetrics.status, 200);
        EXPECT_NE(portalMetrics.body.find("framedag_portal_ws_connections_active"), std::string::npos);
        EXPECT_NE(portalMetrics.body.find("framedag_portal_logged_in_endpoints"), std::string::npos);
    }

    // Reconnect Alice on a brand new WebSocket using reconnectionTicket.
    WsClient alice2(portalPort);
    alice2.send({{"id", 10}, {"event", "relogin"}, {"data", {{"ticket", "invalid-ticket"}}}});
    EXPECT_EQ(alice2.waitForReply(10).value("status", ""), "error");

    alice2.send({{"id", 11}, {"event", "relogin"}, {"data", {{"ticket", ticket}}}});
    auto reloginRep = alice2.waitForReply(11);
    ASSERT_EQ(reloginRep.value("status", ""), "ok") << reloginRep.dump();
    EXPECT_EQ(reloginRep["data"].value("id", ""), alicePid);
    EXPECT_FALSE(reloginRep["data"].value("reconnectionTicket", "").empty());

    alice2.send({{"id", 12}, {"event", "text"}, {"data", {{"to", "all"}, {"message", "after-relogin"}}}});
    EXPECT_EQ(alice2.waitForReply(12).value("status", ""), "ok");
    auto textEv = bob.waitForEvent("text");
    EXPECT_EQ(textEv["data"].value("message", ""), "after-relogin");

    portalServer.stop();
    apiServer.stop();
    confServer->Shutdown();
    cmServer->Shutdown();
}

// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <string>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "ClusterManagerService.h"
#include "MediaHubService.h"
#include <Crypto.h>
#include <Jwt.h>
#include "ManagementApiServer.h"
#include "PortalServer.h"
#include "../support/TestNet.h"

using namespace std::chrono_literals;

namespace {

using json = nlohmann::json;

framedag_test::HttpResponseData doHttps(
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
    return framedag_test::httpRequest(port, method, target, body, headers, true, false);
}

} // namespace

TEST(TlsWssHttpsTest, HttpsCorsDemoAndWssLoginChatLogout)
{
    const std::string certPath = "/tmp/framedag_test_portal_tls_cert.pem";
    const std::string keyPath = "/tmp/framedag_test_portal_tls_key.pem";
    const std::string cmd =
        "openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj \"/CN=localhost\" "
        "-addext \"subjectAltName=DNS:localhost,IP:127.0.0.1\" "
        "-keyout \"" + keyPath + "\" -out \"" + certPath + "\" >/dev/null 2>&1";
    ASSERT_EQ(std::system(cmd.c_str()), 0);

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
        const std::string cmAddr = "127.0.0.1:" + std::to_string(cmPort);

        // 2. MediaHub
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
            req.set_id("conf-tls-1");
            req.set_purpose("media_hub");
            req.mutable_info()->set_ip("127.0.0.1");
            req.mutable_info()->set_grpcport(confPort);
            req.mutable_info()->set_maxload(1.0);
            req.mutable_info()->set_state(2);
            framedag::cluster_manager::JoinReply rep;
            ASSERT_TRUE(cmStub->Join(&ctx, req, &rep).ok());
        }

        // 3. ManagementApiServer (HTTPS + CORS + demo/index.html)
        const auto apiKey = framedag_auth::generateApiKey("testtls");
        framedag_mgmt::ManagementApiConfig apiCfg;
        apiCfg.httpIp = "127.0.0.1";
        apiCfg.httpPort = 0;
        apiCfg.dbPath = ":memory:";
        apiCfg.clusterManagerAddress = cmAddr;
        apiCfg.bootstrapAdminPassword = "TestPassword!23";
        apiCfg.bootstrapApiKey = apiKey.fullKey;
        apiCfg.internalToken = "tls-internal-token";
        apiCfg.tlsCertFile = certPath;
        apiCfg.tlsKeyFile = keyPath;
        apiCfg.demoDir = FRAMEDAG_DEMO_DIR;
        framedag_mgmt::ManagementApiServer apiServer(apiCfg);
        ASSERT_TRUE(apiServer.start());
        ASSERT_TRUE(apiServer.isTlsEnabled());
        const uint16_t apiPort = apiServer.listeningPort();

        // 4. PortalServer (WSS + HTTPS token verification)
        framedag_portal::PortalConfig portalCfg;
        portalCfg.wsIp = "127.0.0.1";
        portalCfg.wsPort = 0;
        portalCfg.workerId = "portal-tls-1";
        portalCfg.clusterManagerAddress = cmAddr;
        portalCfg.managementApiAddress = "127.0.0.1:" + std::to_string(apiPort);
        portalCfg.managementApiTls = true;
        portalCfg.managementApiTlsVerify = false;
        portalCfg.internalToken = "tls-internal-token";
        portalCfg.tlsCertFile = certPath;
        portalCfg.tlsKeyFile = keyPath;
        framedag_portal::PortalServer portalServer(portalCfg);
        ASSERT_TRUE(portalServer.start());
        ASSERT_TRUE(portalServer.isTlsEnabled());
        std::string regErr;
        ASSERT_TRUE(portalServer.registerWithCluster(regErr)) << regErr;
        const uint16_t portalPort = portalServer.listeningPort();

        // Verify HTTPS GET / serves demo/index.html with CORS headers
        auto demoRes = doHttps(apiPort, "GET", "/");
        EXPECT_EQ(demoRes.status, 200);
        EXPECT_NE(demoRes.header("Content-Type").find("text/html"), std::string::npos);
        EXPECT_EQ(demoRes.header("Access-Control-Allow-Origin"),
                  "https://127.0.0.1:" + std::to_string(apiPort));
        EXPECT_NE(demoRes.body.find("RTCPeerConnection"), std::string::npos);

        // Verify HTTPS OPTIONS preflight
        auto optRes = doHttps(apiPort, "OPTIONS", "/v1/sessions");
        EXPECT_EQ(optRes.status, 204);
        EXPECT_EQ(optRes.header("Access-Control-Allow-Origin"),
                  "https://127.0.0.1:" + std::to_string(apiPort));

        // Create session over HTTPS Bearer API Key
        const std::string auth = "Bearer " + apiKey.fullKey;
        auto sessionRes = doHttps(apiPort, "POST", "/v1/sessions", R"({"name":"tls-session"})", auth);
        ASSERT_EQ(sessionRes.status, 200) << sessionRes.body;
        auto sessionJson = json::parse(sessionRes.body);
        const std::string sessionId = sessionJson.value("_id", "");
        ASSERT_FALSE(sessionId.empty());

        // Issue MediaSession JWT over HTTPS and confirm framedag.secure=true from cluster portal registration
        auto tokRes = doHttps(
            apiPort, "POST", "/v1/sessions/" + sessionId + "/tokens",
            R"({"user":"tls-alice","role":"presenter"})", auth);
        ASSERT_EQ(tokRes.status, 200) << tokRes.body;
        const std::string tokenStr = tokRes.body;
        framedag_auth::JwtVerifyOptions vopts;
        vopts.expectedIssuer = apiCfg.issuer;
        json decodedPayload;
        std::string verr;
        ASSERT_TRUE(framedag_auth::verifyJwtWithJwk(
            tokenStr, apiServer.signingKey().toPublicJwk(), vopts, decodedPayload, verr))
            << verr;
        EXPECT_TRUE(decodedPayload["framedag"].value("secure", false));

        auto tokBobRes = doHttps(
            apiPort, "POST", "/v1/sessions/" + sessionId + "/tokens",
            R"({"user":"tls-bob","role":"presenter"})", auth);
        ASSERT_EQ(tokBobRes.status, 200) << tokBobRes.body;
        const std::string tokenBob = tokBobRes.body;

        // Connect two clients over WSS, login (verified over HTTPS), broadcast chat text, and logout
        framedag_test::TestWsClient alice(portalPort, true);
        framedag_test::TestWsClient bob(portalPort, true);
        alice.send({{"id", 1}, {"event", "login"}, {"data", {{"token", tokenStr}}}});
        auto loginRep = alice.waitForReply(1);
        ASSERT_EQ(loginRep.value("status", ""), "ok") << loginRep.dump();

        bob.send({{"id", 1}, {"event", "login"}, {"data", {{"token", tokenBob}}}});
        auto bobLoginRep = bob.waitForReply(1);
        ASSERT_EQ(bobLoginRep.value("status", ""), "ok") << bobLoginRep.dump();

        alice.send({{"id", 2}, {"event", "text"}, {"data", {{"to", "all"}, {"message", "hello-wss"}}}});
        auto textRep = alice.waitForReply(2);
        EXPECT_EQ(textRep.value("status", ""), "ok") << textRep.dump();
        auto textEv = bob.waitForEvent("text");
        EXPECT_EQ(textEv["data"].value("message", ""), "hello-wss");

        bob.send({{"id", 2}, {"event", "logout"}, {"data", json::object()}});
        EXPECT_EQ(bob.waitForReply(2).value("status", ""), "ok");
        alice.send({{"id", 3}, {"event", "logout"}, {"data", json::object()}});
        auto logoutRep = alice.waitForReply(3);
        EXPECT_EQ(logoutRep.value("status", ""), "ok");

        portalServer.stop();
        apiServer.stop();
        confServer->Shutdown();
        cmServer->Shutdown();
    }

    std::remove(certPath.c_str());
    std::remove(keyPath.c_str());
}

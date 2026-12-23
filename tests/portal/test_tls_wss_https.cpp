// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <string>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "ClusterManagerService.h"
#include "ConferenceAgentService.h"
#include <Crypto.h>
#include <Jwt.h>
#include "ManagementApiServer.h"
#include "PortalServer.h"

using namespace std::chrono_literals;

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace ssl = boost::asio::ssl;
namespace websocket = beast::websocket;
using tcp = boost::asio::ip::tcp;
using json = nlohmann::json;

http::response<http::string_body> doHttps(
    uint16_t port,
    http::verb method,
    const std::string& target,
    const std::string& body = "",
    const std::string& auth = "")
{
    boost::asio::io_context ioc;
    ssl::context sslCtx(ssl::context::tls_client);
    sslCtx.set_verify_mode(ssl::verify_none);
    beast::ssl_stream<beast::tcp_stream> stream(ioc, sslCtx);
    tcp::endpoint ep(boost::asio::ip::make_address("127.0.0.1"), port);
    beast::get_lowest_layer(stream).connect(ep);
    stream.handshake(ssl::stream_base::client);

    http::request<http::string_body> req{method, target, 11};
    req.set(http::field::host, "127.0.0.1:" + std::to_string(port));
    req.set(http::field::content_type, "application/json");
    if (!auth.empty()) req.set(http::field::authorization, auth);
    if (!body.empty()) {
        req.body() = body;
        req.prepare_payload();
    }
    http::write(stream, req);

    beast::flat_buffer buf;
    http::response<http::string_body> res;
    http::read(stream, buf, res);

    beast::error_code ec;
    stream.shutdown(ec);
    return res;
}

class WssClient {
public:
    explicit WssClient(uint16_t port)
        : m_sslCtx(ssl::context::tls_client)
        , m_ws(m_ioc, m_sslCtx)
    {
        m_sslCtx.set_verify_mode(ssl::verify_none);
        tcp::endpoint ep(boost::asio::ip::make_address("127.0.0.1"), port);
        beast::get_lowest_layer(m_ws).connect(ep);
        m_ws.next_layer().handshake(ssl::stream_base::client);
        m_ws.handshake("127.0.0.1:" + std::to_string(port), "/");
        m_ws.text(true);
    }

    ~WssClient()
    {
        beast::error_code ec;
        if (m_ws.is_open()) {
            m_ws.close(websocket::close_code::normal, ec);
        }
    }

    void send(const json& msg)
    {
        const std::string payload = msg.dump();
        m_ws.write(boost::asio::buffer(payload));
    }

    json readNext(int timeoutMs = 4000)
    {
        if (!m_pending.empty()) {
            json out = std::move(m_pending.front());
            m_pending.pop_front();
            return out;
        }
        beast::flat_buffer buf;
        beast::get_lowest_layer(m_ws).expires_after(std::chrono::milliseconds{timeoutMs});
        m_ws.read(buf);
        return json::parse(beast::buffers_to_string(buf.data()));
    }

    json waitForReply(int reqId, int maxMsgs = 16)
    {
        std::deque<json> saved;
        for (int i = 0; i < maxMsgs; ++i) {
            json m = readNext(4000);
            if (m.contains("id") && m["id"].is_number_integer() && m["id"].get<int>() == reqId) {
                for (auto& s : saved) m_pending.push_back(std::move(s));
                return m;
            }
            saved.push_back(std::move(m));
        }
        return json{{"status", "timeout"}};
    }

    json waitForEvent(const std::string& eventName, int maxMsgs = 16)
    {
        std::deque<json> saved;
        for (int i = 0; i < maxMsgs; ++i) {
            json m = readNext(4000);
            if (m.value("event", "") == eventName) {
                for (auto& s : saved) m_pending.push_back(std::move(s));
                return m;
            }
            saved.push_back(std::move(m));
        }
        return json::object();
    }

private:
    boost::asio::io_context m_ioc;
    ssl::context m_sslCtx;
    websocket::stream<beast::ssl_stream<beast::tcp_stream>> m_ws;
    std::deque<json> m_pending;
};

} // namespace

TEST(TlsWssHttpsTest, HttpsCorsDemoAndWssLoginChatLogout)
{
    const std::string certPath = "/tmp/owt_test_portal_tls_cert.pem";
    const std::string keyPath = "/tmp/owt_test_portal_tls_key.pem";
    const std::string cmd =
        "openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj \"/CN=localhost\" "
        "-addext \"subjectAltName=DNS:localhost,IP:127.0.0.1\" "
        "-keyout \"" + keyPath + "\" -out \"" + certPath + "\" >/dev/null 2>&1";
    ASSERT_EQ(std::system(cmd.c_str()), 0);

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
        const std::string cmAddr = "127.0.0.1:" + std::to_string(cmPort);

        // 2. ConferenceAgent
        owt_conference::ConferenceAgentConfig confCfg;
        confCfg.clusterManagerAddress = cmAddr;
        owt_conference::ConferenceAgentService confSvc(confCfg);
        int confPort = 0;
        grpc::ServerBuilder cB;
        cB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &confPort);
        cB.RegisterService(&confSvc);
        auto confServer = cB.BuildAndStart();
        ASSERT_NE(confServer, nullptr);

        auto cmStub = owt::cluster_manager::ClusterManager::NewStub(
            grpc::CreateChannel(cmAddr, grpc::InsecureChannelCredentials()));
        {
            grpc::ClientContext ctx;
            owt::cluster_manager::JoinInfo req;
            req.set_id("conf-tls-1");
            req.set_purpose("conference");
            req.mutable_info()->set_ip("127.0.0.1");
            req.mutable_info()->set_grpcport(confPort);
            req.mutable_info()->set_maxload(1.0);
            req.mutable_info()->set_state(2);
            owt::cluster_manager::JoinReply rep;
            ASSERT_TRUE(cmStub->Join(&ctx, req, &rep).ok());
        }

        // 3. ManagementApiServer (HTTPS + CORS + demo/index.html)
        const auto apiKey = owt_auth::generateApiKey("testtls");
        owt_mgmt::ManagementApiConfig apiCfg;
        apiCfg.httpIp = "127.0.0.1";
        apiCfg.httpPort = 0;
        apiCfg.dbPath = ":memory:";
        apiCfg.clusterManagerAddress = cmAddr;
        apiCfg.bootstrapAdminPassword = "TestPassword!23";
        apiCfg.bootstrapApiKey = apiKey.fullKey;
        apiCfg.internalToken = "tls-internal-token";
        apiCfg.tlsCertFile = certPath;
        apiCfg.tlsKeyFile = keyPath;
        apiCfg.demoDir = OWT_DEMO_DIR;
        owt_mgmt::ManagementApiServer apiServer(apiCfg);
        ASSERT_TRUE(apiServer.start());
        ASSERT_TRUE(apiServer.isTlsEnabled());
        const uint16_t apiPort = apiServer.listeningPort();

        // 4. PortalServer (WSS + HTTPS token verification)
        owt_portal::PortalConfig portalCfg;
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
        owt_portal::PortalServer portalServer(portalCfg);
        ASSERT_TRUE(portalServer.start());
        ASSERT_TRUE(portalServer.isTlsEnabled());
        std::string regErr;
        ASSERT_TRUE(portalServer.registerWithCluster(regErr)) << regErr;
        const uint16_t portalPort = portalServer.listeningPort();

        // Verify HTTPS GET / serves demo/index.html with CORS headers
        auto demoRes = doHttps(apiPort, http::verb::get, "/");
        EXPECT_EQ(demoRes.result(), http::status::ok);
        EXPECT_NE(std::string(demoRes[http::field::content_type]).find("text/html"), std::string::npos);
        EXPECT_EQ(std::string(demoRes[http::field::access_control_allow_origin]), "*");
        EXPECT_NE(demoRes.body().find("RTCPeerConnection"), std::string::npos);

        // Verify HTTPS OPTIONS preflight
        auto optRes = doHttps(apiPort, http::verb::options, "/v1/rooms");
        EXPECT_EQ(optRes.result(), http::status::no_content);
        EXPECT_EQ(std::string(optRes[http::field::access_control_allow_origin]), "*");

        // Create room over HTTPS Bearer API Key
        const std::string auth = "Bearer " + apiKey.fullKey;
        auto roomRes = doHttps(apiPort, http::verb::post, "/v1/rooms", R"({"name":"tls-room"})", auth);
        ASSERT_EQ(roomRes.result(), http::status::ok) << roomRes.body();
        auto roomJson = json::parse(roomRes.body());
        const std::string roomId = roomJson.value("_id", "");
        ASSERT_FALSE(roomId.empty());

        // Issue Room JWT over HTTPS and confirm owt.secure=true from cluster portal registration
        auto tokRes = doHttps(
            apiPort, http::verb::post, "/v1/rooms/" + roomId + "/tokens",
            R"({"user":"tls-alice","role":"presenter"})", auth);
        ASSERT_EQ(tokRes.result(), http::status::ok) << tokRes.body();
        const std::string tokenStr = tokRes.body();
        owt_auth::JwtVerifyOptions vopts;
        vopts.expectedIssuer = apiCfg.issuer;
        json decodedPayload;
        std::string verr;
        ASSERT_TRUE(owt_auth::verifyJwtWithJwk(
            tokenStr, apiServer.signingKey().toPublicJwk(), vopts, decodedPayload, verr))
            << verr;
        EXPECT_TRUE(decodedPayload["owt"].value("secure", false));

        auto tokBobRes = doHttps(
            apiPort, http::verb::post, "/v1/rooms/" + roomId + "/tokens",
            R"({"user":"tls-bob","role":"presenter"})", auth);
        ASSERT_EQ(tokBobRes.result(), http::status::ok) << tokBobRes.body();
        const std::string tokenBob = tokBobRes.body();

        // Connect two clients over WSS, login (verified over HTTPS), broadcast chat text, and logout
        WssClient alice(portalPort);
        WssClient bob(portalPort);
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

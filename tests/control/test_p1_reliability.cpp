// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <deque>
#include <memory>
#include <string>
#include <thread>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "ClusterManagerService.h"
#include "ClusterWorkerClient.h"
#include "ConferenceAgentService.h"
#include <Crypto.h>
#include "ManagementApiServer.h"
#include "PortalServer.h"

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = boost::asio::ip::tcp;
using json = nlohmann::json;

http::response<http::string_body> doHttp(
    uint16_t port,
    http::verb method,
    const std::string& target,
    const std::string& body = "",
    const std::string& auth = "")
{
    boost::asio::io_context ioc;
    tcp::socket socket(ioc);
    socket.connect(tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));
    http::request<http::string_body> req{method, target, 11};
    req.set(http::field::host, "127.0.0.1:" + std::to_string(port));
    req.set(http::field::content_type, "application/json");
    if (!auth.empty()) req.set(http::field::authorization, auth);
    if (!body.empty()) {
        req.body() = body;
        req.prepare_payload();
    }
    http::write(socket, req);
    beast::flat_buffer buf;
    http::response<http::string_body> res;
    http::read(socket, buf, res);
    beast::error_code ec;
    socket.shutdown(tcp::socket::shutdown_both, ec);
    return res;
}

class WsClient {
public:
    explicit WsClient(uint16_t port)
        : m_ws(m_ioc)
    {
        tcp::endpoint ep(boost::asio::ip::make_address("127.0.0.1"), port);
        m_ws.next_layer().connect(ep);
        m_ws.handshake("127.0.0.1:" + std::to_string(port), "/");
        m_ws.text(true);
    }

    ~WsClient()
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
        beast::get_lowest_layer(m_ws).expires_after(std::chrono::milliseconds(timeoutMs));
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
    websocket::stream<beast::tcp_stream> m_ws;
    std::deque<json> m_pending;
};

} // namespace

TEST(P1ReliabilityTest, ClusterWorkerHeartbeatAndAutoRejoin)
{
    owt_cluster::ClusterManagerConfig cmCfg;
    cmCfg.checkAlivePeriodMs = 80;
    cmCfg.checkAliveCount = 2;
    owt_cluster::ClusterManagerService cmSvc(cmCfg);
    int cmPort = 0;
    grpc::ServerBuilder cmB;
    cmB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &cmPort);
    cmB.RegisterService(&cmSvc);
    auto cmServer = cmB.BuildAndStart();
    ASSERT_NE(cmServer, nullptr);
    const std::string cmAddr = "127.0.0.1:" + std::to_string(cmPort);

    owt_cluster::ClusterWorkerClient::Config wc;
    wc.clusterManagerAddress = cmAddr;
    wc.workerId = "hb-webrtc-1";
    wc.purpose = "webrtc";
    wc.ip = "127.0.0.1";
    wc.grpcPort = 51001;
    wc.heartbeatIntervalMs = 50;
    wc.loadProvider = []() { return 0.25; };

    owt_cluster::ClusterWorkerClient worker(wc);
    std::string err;
    ASSERT_TRUE(worker.start(&err)) << err;

    // Wait > 2x eviction timeout; heartbeats must keep worker alive.
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    auto cmStub = owt::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel(cmAddr, grpc::InsecureChannelCredentials()));
    {
        grpc::ClientContext ctx;
        owt::cluster_manager::ScheduleRequest req;
        req.set_purpose("webrtc");
        req.set_task("t1");
        owt::cluster_manager::JoinInfo rep;
        ASSERT_TRUE(cmStub->Schedule(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "hb-webrtc-1");
        EXPECT_NEAR(rep.info().load(), 0.25, 0.01);
    }

    // Simulate eviction / restart by calling Quit directly on ClusterManager.
    {
        grpc::ClientContext ctx;
        owt::cluster_manager::TaskRequest req;
        req.set_id("hb-webrtc-1");
        owt::SimpleReply rep;
        ASSERT_TRUE(cmStub->Quit(&ctx, req, &rep).ok());
    }

    // Wait for auto-rejoin via heartbeat failure detection.
    bool rejoined = false;
    for (int i = 0; i < 20; ++i) {
        if (worker.rejoinCount() >= 1) {
            rejoined = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    EXPECT_TRUE(rejoined);

    {
        grpc::ClientContext ctx;
        owt::cluster_manager::ScheduleRequest req;
        req.set_purpose("webrtc");
        req.set_task("t2");
        owt::cluster_manager::JoinInfo rep;
        ASSERT_TRUE(cmStub->Schedule(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "hb-webrtc-1");
    }

    worker.stop();
    cmServer->Shutdown();
}

TEST(P1ReliabilityTest, PortalReloginAndPrometheusMetrics)
{
    owt_cluster::ClusterManagerConfig cmCfg;
    owt_cluster::ClusterManagerService cmSvc(cmCfg);
    int cmPort = 0;
    grpc::ServerBuilder cmB;
    cmB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &cmPort);
    cmB.RegisterService(&cmSvc);
    auto cmServer = cmB.BuildAndStart();
    ASSERT_NE(cmServer, nullptr);
    const std::string cmAddr = "127.0.0.1:" + std::to_string(cmPort);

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
        req.set_id("conf-p1-1");
        req.set_purpose("conference");
        req.mutable_info()->set_ip("127.0.0.1");
        req.mutable_info()->set_grpcport(confPort);
        req.mutable_info()->set_maxload(1.0);
        req.mutable_info()->set_state(2);
        owt::cluster_manager::JoinReply rep;
        ASSERT_TRUE(cmStub->Join(&ctx, req, &rep).ok());
    }

    const auto apiKey = owt_auth::generateApiKey("testp1");
    owt_mgmt::ManagementApiConfig apiCfg;
    apiCfg.httpIp = "127.0.0.1";
    apiCfg.httpPort = 0;
    apiCfg.dbPath = ":memory:";
    apiCfg.clusterManagerAddress = cmAddr;
    apiCfg.bootstrapAdminPassword = "TestPassword!23";
    apiCfg.bootstrapApiKey = apiKey.fullKey;
    apiCfg.internalToken = "p1-internal-token";
    owt_mgmt::ManagementApiServer apiServer(apiCfg);
    ASSERT_TRUE(apiServer.start());
    const uint16_t apiPort = apiServer.listeningPort();

    owt_portal::PortalConfig portalCfg;
    portalCfg.wsIp = "127.0.0.1";
    portalCfg.wsPort = 0;
    portalCfg.workerId = "portal-p1-1";
    portalCfg.clusterManagerAddress = cmAddr;
    portalCfg.managementApiAddress = "127.0.0.1:" + std::to_string(apiPort);
    portalCfg.internalToken = "p1-internal-token";
    owt_portal::PortalServer portalServer(portalCfg);
    ASSERT_TRUE(portalServer.start());
    std::string regErr;
    ASSERT_TRUE(portalServer.registerWithCluster(regErr)) << regErr;
    const uint16_t portalPort = portalServer.listeningPort();

    const std::string auth = "Bearer " + apiKey.fullKey;
    auto roomRes = doHttp(apiPort, http::verb::post, "/v1/rooms", R"({"name":"relogin-room"})", auth);
    ASSERT_EQ(roomRes.result(), http::status::ok);
    const std::string roomId = json::parse(roomRes.body()).value("_id", "");
    ASSERT_FALSE(roomId.empty());

    auto tokAlice = doHttp(apiPort, http::verb::post, "/v1/rooms/" + roomId + "/tokens",
                           R"({"user":"alice","role":"presenter"})", auth).body();
    auto tokBob = doHttp(apiPort, http::verb::post, "/v1/rooms/" + roomId + "/tokens",
                         R"({"user":"bob","role":"presenter"})", auth).body();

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
        auto mgmtMetrics = doHttp(apiPort, http::verb::get, "/metrics");
        EXPECT_EQ(mgmtMetrics.result(), http::status::ok);
        EXPECT_NE(mgmtMetrics.body().find("owt_mgmt_rooms_created_total"), std::string::npos);
        EXPECT_NE(mgmtMetrics.body().find("owt_mgmt_tokens_issued_total"), std::string::npos);

        auto portalMetrics = doHttp(portalPort, http::verb::get, "/metrics");
        EXPECT_EQ(portalMetrics.result(), http::status::ok);
        EXPECT_NE(portalMetrics.body().find("owt_portal_ws_connections_active"), std::string::npos);
        EXPECT_NE(portalMetrics.body().find("owt_portal_logged_in_participants"), std::string::npos);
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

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

#include "AudioAgentService.h"
#include "ClusterManagerService.h"
#include "ConferenceAgentService.h"
#include <Crypto.h>
#include "ManagementApiServer.h"
#include "PortalServer.h"
#include "VideoAgentService.h"
#include "WebRtcAgentService.h"

using namespace std::chrono_literals;

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = boost::asio::ip::tcp;
using json = nlohmann::json;

const char* kTestOfferSdp =
    "v=0\r\n"
    "o=- 987654321 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "a=group:BUNDLE 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=rtcp:9 IN IP4 0.0.0.0\r\n"
    "a=ice-ufrag:portaltest\r\n"
    "a=ice-pwd:portaltestpassword123456\r\n"
    "a=fingerprint:sha-256 00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n"
    "a=setup:actpass\r\n"
    "a=mid:0\r\n"
    "a=sendonly\r\n"
    "a=rtcp-mux\r\n"
    "a=rtpmap:96 VP8/90000\r\n";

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
        close();
    }

    void close()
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

    json readNext(int timeoutMs = 3000)
    {
        if (!m_pending.empty()) {
            json out = std::move(m_pending.front());
            m_pending.pop_front();
            return out;
        }
        beast::flat_buffer buf;
        beast::get_lowest_layer(m_ws).expires_after(std::chrono::milliseconds{timeoutMs});
        m_ws.read(buf);
        const std::string text = beast::buffers_to_string(buf.data());
        return json::parse(text);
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

TEST(PortalE2ETest, FullSevenServiceSfuAndMcuWorkflow)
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

    // 2. WebRtcAgent
    owt_webrtc::WebRtcAgentConfig rtcCfg;
    rtcCfg.internalIp = "127.0.0.1";
    rtcCfg.includeLoopback = true;
    owt_webrtc::WebRtcAgentService rtcSvc(rtcCfg);
    int rtcPort = 0;
    grpc::ServerBuilder rtcB;
    rtcB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &rtcPort);
    rtcB.RegisterService(&rtcSvc);
    auto rtcServer = rtcB.BuildAndStart();
    ASSERT_NE(rtcServer, nullptr);

    // 3. AudioAgent
    owt_audio::AudioAgentConfig audioCfg;
    audioCfg.internalIp = "127.0.0.1";
    owt_audio::AudioAgentService audioSvc(audioCfg);
    int audioPort = 0;
    grpc::ServerBuilder aB;
    aB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &audioPort);
    aB.RegisterService(&audioSvc);
    auto audioServer = aB.BuildAndStart();
    ASSERT_NE(audioServer, nullptr);

    // 4. VideoAgent
    owt_video::VideoAgentConfig videoCfg;
    videoCfg.internalIp = "127.0.0.1";
    videoCfg.defaultWidth = 320;
    videoCfg.defaultHeight = 160;
    videoCfg.defaultFramerate = 15;
    owt_video::VideoAgentService videoSvc(videoCfg);
    int videoPort = 0;
    grpc::ServerBuilder vB;
    vB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &videoPort);
    vB.RegisterService(&videoSvc);
    auto videoServer = vB.BuildAndStart();
    ASSERT_NE(videoServer, nullptr);

    // 5. ConferenceAgent
    owt_conference::ConferenceAgentConfig confCfg;
    confCfg.clusterManagerAddress = cmAddr;
    confCfg.defaultMixViews = {"common"};
    owt_conference::ConferenceAgentService confSvc(confCfg);
    int confPort = 0;
    grpc::ServerBuilder cB;
    cB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &confPort);
    cB.RegisterService(&confSvc);
    auto confServer = cB.BuildAndStart();
    ASSERT_NE(confServer, nullptr);

    // Register media & conference workers in ClusterManager
    auto cmStub = owt::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel(cmAddr, grpc::InsecureChannelCredentials()));
    auto regWorker = [&](const std::string& id, const std::string& purpose, int p) {
        grpc::ClientContext ctx;
        owt::cluster_manager::JoinInfo req;
        req.set_id(id);
        req.set_purpose(purpose);
        req.mutable_info()->set_ip("127.0.0.1");
        req.mutable_info()->set_grpcport(p);
        req.mutable_info()->set_maxload(1.0);
        req.mutable_info()->set_state(2);
        owt::cluster_manager::JoinReply rep;
        ASSERT_TRUE(cmStub->Join(&ctx, req, &rep).ok());
    };
    regWorker("rtc-1", "webrtc", rtcPort);
    regWorker("aud-1", "audio", audioPort);
    regWorker("vid-1", "video", videoPort);
    regWorker("conf-1", "conference", confPort);

    // 6. ManagementApiServer
    owt_mgmt::ManagementApiConfig apiCfg;
    apiCfg.httpIp = "127.0.0.1";
    apiCfg.httpPort = 0;
    apiCfg.dbPath = ":memory:";
    apiCfg.clusterManagerAddress = cmAddr;
    const auto apiKey = owt_auth::generateApiKey("testportal");
    apiCfg.bootstrapAdminPassword = "TestPassword!23";
    apiCfg.bootstrapApiKey = apiKey.fullKey;
    apiCfg.internalToken = "portal-e2e-internal-token";
    owt_mgmt::ManagementApiServer apiServer(apiCfg);
    ASSERT_TRUE(apiServer.start());
    const uint16_t apiPort = apiServer.listeningPort();

    // 7. PortalServer
    owt_portal::PortalConfig portalCfg;
    portalCfg.wsIp = "127.0.0.1";
    portalCfg.wsPort = 0;
    portalCfg.clusterManagerAddress = cmAddr;
    portalCfg.managementApiAddress = "127.0.0.1:" + std::to_string(apiPort);
    portalCfg.internalToken = "portal-e2e-internal-token";
    owt_portal::PortalServer portalServer(portalCfg);
    ASSERT_TRUE(portalServer.start());
    const uint16_t portalPort = portalServer.listeningPort();
    std::string regErr;
    ASSERT_TRUE(portalServer.registerWithCluster(regErr)) << regErr;

    // Health checks on both HTTP endpoints
    EXPECT_EQ(doHttp(apiPort, http::verb::get, "/health").result(), http::status::ok);
    EXPECT_EQ(doHttp(portalPort, http::verb::get, "/health").result(), http::status::ok);

    // Create room via Bearer API Key REST
    const std::string auth = "Bearer " + apiKey.fullKey;
    auto roomRes = doHttp(apiPort, http::verb::post, "/v1/rooms", R"({"name":"E2ERoom"})", auth);
    ASSERT_EQ(roomRes.result(), http::status::ok);
    const std::string roomId = json::parse(roomRes.body())["_id"].get<std::string>();

    // Issue tokens for Alice and Bob (host scheduled from ClusterManager -> portalPort!)
    auto tokAliceRes = doHttp(
        apiPort, http::verb::post, "/v1/rooms/" + roomId + "/tokens",
        R"({"user":"alice","role":"presenter"})", auth);
    ASSERT_EQ(tokAliceRes.result(), http::status::ok);
    const std::string tokAlice = tokAliceRes.body();

    auto tokBobRes = doHttp(
        apiPort, http::verb::post, "/v1/rooms/" + roomId + "/tokens",
        R"({"user":"bob","role":"presenter"})", auth);
    ASSERT_EQ(tokBobRes.result(), http::status::ok);
    const std::string tokBob = tokBobRes.body();

    // Connect two WebSocket clients
    WsClient alice(portalPort);
    WsClient bob(portalPort);

    // Alice login
    alice.send({{"id", 1}, {"event", "login"}, {"data", {{"token", tokAlice}}}});
    auto aliceLogin = alice.waitForReply(1);
    ASSERT_EQ(aliceLogin.value("status", ""), "ok") << aliceLogin.dump();
    EXPECT_EQ(aliceLogin["data"]["room"]["id"], roomId);
    EXPECT_EQ(aliceLogin["data"]["room"]["streams"].size(), 1u);
    const std::string mixedStreamId = aliceLogin["data"]["room"]["streams"][0]["id"].get<std::string>();
    EXPECT_EQ(mixedStreamId, roomId + "-common");

    // Bob login -> Alice receives participant join push
    bob.send({{"id", 1}, {"event", "login"}, {"data", {{"token", tokBob}}}});
    auto bobLogin = bob.waitForReply(1);
    ASSERT_EQ(bobLogin.value("status", ""), "ok") << bobLogin.dump();
    const std::string alicePid = aliceLogin["data"]["id"].get<std::string>();

    auto joinPush = alice.waitForEvent("participant");
    EXPECT_EQ(joinPush["data"]["action"], "join");

    // Token replay attack MUST fail on 3rd client
    {
        WsClient replay(portalPort);
        replay.send({{"id", 1}, {"event", "login"}, {"data", {{"token", tokAlice}}}});
        auto replayRep = replay.waitForReply(1);
        EXPECT_EQ(replayRep.value("status", ""), "error");
    }

    // Bob sends text to Alice
    bob.send({{"id", 2}, {"event", "text"},
              {"data", {{"to", alicePid}, {"message", "hello from bob"}}}});
    ASSERT_EQ(bob.waitForReply(2).value("status", ""), "ok");
    auto textPush = alice.waitForEvent("text");
    EXPECT_EQ(textPush["data"]["message"], "hello from bob");

    // Alice publishes WebRTC video -> Bob receives stream add push
    alice.send({{"id", 2}, {"event", "publish"},
                {"data", {{"type", "webrtc"},
                          {"media", {{"video", {{"codec", "vp8"}}}}}}}});
    auto pubRep = alice.waitForReply(2);
    ASSERT_EQ(pubRep.value("status", ""), "ok") << pubRep.dump();
    const std::string aliceStreamId = pubRep["data"]["id"].get<std::string>();
    const std::string aliceTransportId = pubRep["data"]["transportId"].get<std::string>();

    auto addPush = bob.waitForEvent("stream");
    EXPECT_EQ(addPush["data"]["status"], "add");
    EXPECT_EQ(addPush["data"]["id"], aliceStreamId);

    // Alice sends SDP offer via soac -> receives real WebRtcAgent SDP answer via soac push!
    // (ICE candidate soac notifications may arrive before the answer.)
    alice.send({{"id", 3}, {"event", "soac"},
                {"data", {{"id", aliceTransportId},
                          {"signaling", {{"type", "offer"}, {"sdp", kTestOfferSdp}}}}}});
    ASSERT_EQ(alice.waitForReply(3).value("status", ""), "ok");
    json soacAnswer;
    for (int i = 0; i < 16; ++i) {
        auto ev = alice.waitForEvent("soac");
        ASSERT_FALSE(ev.empty()) << "Timed out waiting for soac answer";
        if (ev["data"]["signaling"].value("type", "") == "answer") {
            soacAnswer = std::move(ev);
            break;
        }
    }
    ASSERT_FALSE(soacAnswer.empty()) << "Did not receive SDP answer soac event";
    EXPECT_NE(soacAnswer["data"]["signaling"]["sdp"].get<std::string>().find("v=0"), std::string::npos);

    // Bob subscribes to Alice's forward stream AND to the mixed MCU stream
    bob.send({{"id", 3}, {"event", "subscribe"},
              {"data", {{"type", "webrtc"},
                        {"media", {{"video", {{"from", aliceStreamId}}}}}}}});
    ASSERT_EQ(bob.waitForReply(3).value("status", ""), "ok");

    bob.send({{"id", 4}, {"event", "subscribe"},
              {"data", {{"type", "webrtc"},
                        {"media", {{"video", {{"from", mixedStreamId}}}}}}}});
    ASSERT_EQ(bob.waitForReply(4).value("status", ""), "ok");

    // Alice pauses video via stream-control
    alice.send({{"id", 4}, {"event", "stream-control"},
                {"data", {{"id", aliceStreamId}, {"operation", "pause"}, {"data", "video"}}}});
    ASSERT_EQ(alice.waitForReply(4).value("status", ""), "ok");

    // Logout & clean reverse-order shutdown
    alice.send({{"id", 5}, {"event", "logout"}, {"data", json::object()}});
    bob.send({{"id", 5}, {"event", "logout"}, {"data", json::object()}});
    EXPECT_EQ(alice.waitForReply(5).value("status", ""), "ok");
    EXPECT_EQ(bob.waitForReply(5).value("status", ""), "ok");
    alice.close();
    bob.close();

    portalServer.stop();
    apiServer.stop();
    confSvc.shutdown();
    confServer->Shutdown();
    videoSvc.shutdown();
    videoServer->Shutdown();
    audioSvc.shutdown();
    audioServer->Shutdown();
    rtcSvc.shutdown();
    rtcServer->Shutdown();
    cmSvc.shutdown();
    cmServer->Shutdown();
}

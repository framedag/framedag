// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "AudioAgentService.h"
#include "ClusterManagerService.h"
#include "ConferenceAgentService.h"
#include "VideoAgentService.h"
#include "WebRtcAgentService.h"

namespace {

using json = nlohmann::json;

const char* kTestVideoOfferSdp =
    "v=0\r\n"
    "o=- 123456789 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "a=group:BUNDLE 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=rtcp:9 IN IP4 0.0.0.0\r\n"
    "a=ice-ufrag:testufrag\r\n"
    "a=ice-pwd:testpassword123456789012\r\n"
    "a=fingerprint:sha-256 00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n"
    "a=setup:actpass\r\n"
    "a=mid:0\r\n"
    "a=sendonly\r\n"
    "a=rtcp-mux\r\n"
    "a=rtpmap:96 VP8/90000\r\n";

} // namespace

TEST(ConferenceAgentTest, RoomStateOamAndNotifications)
{
    owt_conference::ConferenceAgentConfig cfg;
    owt_conference::ConferenceAgentService service(cfg);

    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);

    auto stub = owt::conference_agent::ConferenceAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                            grpc::InsecureChannelCredentials()));

    std::mutex notifMutex;
    std::condition_variable notifCv;
    int gotJoin = 0, gotText = 0, gotStreamAdd = 0, gotDrop = 0;

    grpc::ClientContext listenCtx;
    std::thread listenThread([&] {
        owt::IdRequest lreq;
        lreq.set_id("p1");
        auto reader = stub->ListenToNotifications(&listenCtx, lreq);
        owt::conference_agent::SignalingNotification n;
        while (reader->Read(&n)) {
            std::lock_guard<std::mutex> lock(notifMutex);
            if (n.name() == "participant") {
                auto j = json::parse(n.data(), nullptr, false);
                if (!j.is_discarded() && j.value("action", "") == "join") ++gotJoin;
                if (!j.is_discarded() && j.value("action", "") == "drop") ++gotDrop;
            } else if (n.name() == "text") {
                ++gotText;
            } else if (n.name() == "stream") {
                auto j = json::parse(n.data(), nullptr, false);
                if (!j.is_discarded() && j.value("status", "") == "add") ++gotStreamAdd;
            }
            notifCv.notify_all();
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Join p1 & p2
    for (const char* pid : {"p1", "p2"}) {
        grpc::ClientContext ctx;
        owt::conference_agent::JoinRequest req;
        req.set_roomid("room-1");
        req.mutable_participant()->set_id(pid);
        req.mutable_participant()->set_user(std::string("user-") + pid);
        req.mutable_participant()->set_role("presenter");
        owt::conference_agent::JoinReply rep;
        ASSERT_TRUE(stub->Join(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.room().id(), "room-1");
    }

    // Text p2 -> p1
    {
        grpc::ClientContext ctx;
        owt::conference_agent::TextRequest req;
        req.set_from("p2");
        req.set_to("p1");
        req.set_message("hello");
        owt::SimpleReply rep;
        ASSERT_TRUE(stub->Text(&ctx, req, &rep).ok());
    }

    // Publish forward stream
    {
        grpc::ClientContext ctx;
        owt::conference_agent::RoomPublish req;
        req.set_participantid("p1");
        req.set_streamid("stream-1");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        owt::SimpleReply rep;
        ASSERT_TRUE(stub->Publish(&ctx, req, &rep).ok());
    }

    // Subscribe p2 -> stream-1
    {
        grpc::ClientContext ctx;
        owt::conference_agent::RoomSubscribe req;
        req.set_participantid("p2");
        req.set_subscriptionid("sub-1");
        req.mutable_subinfo()->set_type("webrtc");
        req.mutable_subinfo()->mutable_media()->mutable_video()->set_from("stream-1");
        owt::SimpleReply rep;
        ASSERT_TRUE(stub->Subscribe(&ctx, req, &rep).ok());
    }

    // OAM ControlParticipant revokes video publish permission
    {
        grpc::ClientContext ctx;
        owt::conference_agent::UpdateParticipantRequest req;
        req.set_participantid("p2");
        req.set_jsonpatch(R"([{"op":"replace","path":"/permission/publish/video","value":false}])");
        owt::conference_agent::Participant rep;
        ASSERT_TRUE(stub->ControlParticipant(&ctx, req, &rep).ok());
        EXPECT_FALSE(rep.permission().publish().video());
    }

    // OAM ControlStream pauses video
    {
        grpc::ClientContext ctx;
        owt::conference_agent::ManageControlRequest req;
        req.set_id("stream-1");
        req.add_commands(R"({"op":"replace","path":"/media/video/status","value":"inactive"})");
        owt::conference_agent::Stream rep;
        ASSERT_TRUE(stub->ControlStream(&ctx, req, &rep).ok());
        ASSERT_EQ(rep.media().tracks_size(), 1);
        EXPECT_EQ(rep.media().tracks(0).status(), "inactive");
    }

    // Drop p2
    {
        grpc::ClientContext ctx;
        owt::IdRequest req;
        req.set_id("p2");
        owt::conference_agent::Participant rep;
        ASSERT_TRUE(stub->DropParticipant(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "p2");
    }

    {
        std::unique_lock<std::mutex> lock(notifMutex);
        ASSERT_TRUE(notifCv.wait_for(lock, std::chrono::seconds(2), [&] {
            return gotJoin >= 1 && gotText >= 1 && gotStreamAdd >= 1 && gotDrop >= 1;
        })) << "join=" << gotJoin << " text=" << gotText
            << " add=" << gotStreamAdd << " drop=" << gotDrop;
    }

    // Destroy & clean shutdown
    {
        grpc::ClientContext ctx;
        owt::SimpleReply rep;
        EXPECT_TRUE(stub->Destroy(&ctx, owt::Empty{}, &rep).ok());
    }
    listenCtx.TryCancel();
    listenThread.join();
    service.shutdown();
    server->Shutdown();
}

TEST(ConferenceAgentTest, FullOrchestrationWithClusterWebRtcAndMcu)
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

    // Register media workers into ClusterManager
    auto cmStub = owt::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(cmPort),
                            grpc::InsecureChannelCredentials()));
    auto registerWorker = [&](const std::string& id, const std::string& purpose, int p) {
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
    registerWorker("rtc-1", "webrtc", rtcPort);
    registerWorker("aud-1", "audio", audioPort);
    registerWorker("vid-1", "video", videoPort);

    // 5. ConferenceAgent backed by ClusterManager
    owt_conference::ConferenceAgentConfig confCfg;
    confCfg.clusterManagerAddress = "127.0.0.1:" + std::to_string(cmPort);
    confCfg.defaultMixViews = {"common"};
    owt_conference::ConferenceAgentService confSvc(confCfg);
    int confPort = 0;
    grpc::ServerBuilder cB;
    cB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &confPort);
    cB.RegisterService(&confSvc);
    auto confServer = cB.BuildAndStart();
    ASSERT_NE(confServer, nullptr);

    auto confStub = owt::conference_agent::ConferenceAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(confPort),
                            grpc::InsecureChannelCredentials()));

    // Listen for relayed SDP answer from WebRtcAgent
    std::mutex sdpMutex;
    std::condition_variable sdpCv;
    bool gotAnswer = false;
    grpc::ClientContext listenCtx;
    std::thread listenThread([&] {
        owt::IdRequest lreq;
        lreq.set_id("alice");
        auto reader = confStub->ListenToNotifications(&listenCtx, lreq);
        owt::conference_agent::SignalingNotification n;
        while (reader->Read(&n)) {
            if (n.name() == "soac") {
                auto j = json::parse(n.data(), nullptr, false);
                if (!j.is_discarded() && j.contains("signaling") &&
                    j["signaling"].value("type", "") == "answer") {
                    std::lock_guard<std::mutex> lock(sdpMutex);
                    gotAnswer = true;
                    sdpCv.notify_all();
                }
            }
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Join triggers AudioAgent + VideoAgent mixer init
    owt::conference_agent::JoinReply joinRep;
    {
        grpc::ClientContext ctx;
        owt::conference_agent::JoinRequest req;
        req.set_roomid("orch-room");
        req.mutable_participant()->set_id("alice");
        req.mutable_participant()->set_user("Alice");
        req.mutable_participant()->set_role("presenter");
        ASSERT_TRUE(confStub->Join(&ctx, req, &joinRep).ok());
        ASSERT_EQ(joinRep.room().streams_size(), 1);
        EXPECT_EQ(joinRep.room().streams(0).type(), "mixed");
        EXPECT_EQ(joinRep.room().streams(0).id(), "orch-room-common");
    }

    // Publish triggers real WebRtcAgent CreateTransport + Publish
    {
        grpc::ClientContext ctx;
        owt::conference_agent::RoomPublish req;
        req.set_participantid("alice");
        req.set_streamid("alice-pub");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->set_transportid("tr-alice");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        owt::SimpleReply rep;
        ASSERT_TRUE(confStub->Publish(&ctx, req, &rep).ok());
    }

    // Relay SDP offer through ConferenceAgent -> WebRtcAgent -> SDP answer notification
    {
        grpc::ClientContext ctx;
        owt::conference_agent::SignalingRequest req;
        req.set_id("tr-alice");
        req.mutable_signaling()->set_type("offer");
        req.mutable_signaling()->set_sdp(kTestVideoOfferSdp);
        owt::SimpleReply rep;
        ASSERT_TRUE(confStub->OnSessionSignaling(&ctx, req, &rep).ok());
    }
    {
        std::unique_lock<std::mutex> lock(sdpMutex);
        ASSERT_TRUE(sdpCv.wait_for(lock, std::chrono::seconds(5), [&] {
            return gotAnswer;
        })) << "Did not receive relayed SDP answer from WebRtcAgent";
    }

    // Add alice-pub to common mix view (triggers real Audio/Video Agent AddInput + Linkup)
    {
        grpc::ClientContext ctx;
        owt::conference_agent::ManageControlRequest req;
        req.set_id("alice-pub");
        req.add_commands(R"({"op":"add","path":"/info/inViews","value":"common"})");
        owt::conference_agent::Stream rep;
        ASSERT_TRUE(confStub->ControlStream(&ctx, req, &rep).ok());
        ASSERT_EQ(rep.info().inviews_size(), 1);
        EXPECT_EQ(rep.info().inviews(0), "common");
    }

    // Subscribe to mixed stream (triggers VideoAgent::Generate + WebRtcAgent::Subscribe/Linkup)
    {
        grpc::ClientContext ctx;
        owt::conference_agent::RoomSubscribe req;
        req.set_participantid("alice");
        req.set_subscriptionid("alice-sub-mix");
        req.mutable_subinfo()->set_type("webrtc");
        req.mutable_subinfo()->set_transportid("tr-alice-sub");
        req.mutable_subinfo()->mutable_media()->mutable_video()->set_from("orch-room-common");
        owt::SimpleReply rep;
        ASSERT_TRUE(confStub->Subscribe(&ctx, req, &rep).ok());
    }

    // Destroy & ordered shutdown
    {
        grpc::ClientContext ctx;
        owt::SimpleReply rep;
        EXPECT_TRUE(confStub->Destroy(&ctx, owt::Empty{}, &rep).ok());
    }
    listenCtx.TryCancel();
    listenThread.join();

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

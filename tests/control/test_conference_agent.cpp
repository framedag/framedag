// Copyright (C) <2026> FrameDAG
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


using namespace std::chrono_literals;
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
    framedag_conference::ConferenceAgentConfig cfg;
    framedag_conference::ConferenceAgentService service(cfg);

    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);

    auto stub = framedag::conference_agent::ConferenceAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                            grpc::InsecureChannelCredentials()));

    std::mutex notifMutex;
    std::condition_variable notifCv;
    int gotJoin = 0, gotText = 0, gotStreamAdd = 0, gotDrop = 0;

    grpc::ClientContext listenCtx;
    std::jthread listenThread([&] {
        framedag::IdRequest lreq;
        lreq.set_id("p1");
        auto reader = stub->ListenToNotifications(&listenCtx, lreq);
        framedag::conference_agent::SignalingNotification n;
        while (reader->Read(&n)) {
            std::scoped_lock lock(notifMutex);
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
    std::this_thread::sleep_for(50ms);

    // Join p1 & p2
    for (const char* pid : {"p1", "p2"}) {
        grpc::ClientContext ctx;
        framedag::conference_agent::JoinRequest req;
        req.set_roomid("room-1");
        req.mutable_participant()->set_id(pid);
        req.mutable_participant()->set_user(std::string("user-") + pid);
        req.mutable_participant()->set_role("presenter");
        framedag::conference_agent::JoinReply rep;
        ASSERT_TRUE(stub->Join(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.room().id(), "room-1");
    }

    // Text p2 -> p1
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::TextRequest req;
        req.set_from("p2");
        req.set_to("p1");
        req.set_message("hello");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Text(&ctx, req, &rep).ok());
    }

    // Publish forward stream
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::RoomPublish req;
        req.set_participantid("p1");
        req.set_streamid("stream-1");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Publish(&ctx, req, &rep).ok());
    }

    // Subscribe p2 -> stream-1
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::RoomSubscribe req;
        req.set_participantid("p2");
        req.set_subscriptionid("sub-1");
        req.mutable_subinfo()->set_type("webrtc");
        req.mutable_subinfo()->mutable_media()->mutable_video()->set_from("stream-1");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Subscribe(&ctx, req, &rep).ok());
    }

    // OAM ControlParticipant revokes video publish permission
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::UpdateParticipantRequest req;
        req.set_participantid("p2");
        req.set_jsonpatch(R"([{"op":"replace","path":"/permission/publish/video","value":false}])");
        framedag::conference_agent::Participant rep;
        ASSERT_TRUE(stub->ControlParticipant(&ctx, req, &rep).ok());
        EXPECT_FALSE(rep.permission().publish().video());
    }

    // OAM ControlStream pauses video
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ManageControlRequest req;
        req.set_id("stream-1");
        req.add_commands(R"({"op":"replace","path":"/media/video/status","value":"inactive"})");
        framedag::conference_agent::Stream rep;
        ASSERT_TRUE(stub->ControlStream(&ctx, req, &rep).ok());
        ASSERT_EQ(rep.media().tracks_size(), 1);
        EXPECT_EQ(rep.media().tracks(0).status(), "inactive");
    }

    // Drop p2
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("p2");
        framedag::conference_agent::Participant rep;
        ASSERT_TRUE(stub->DropParticipant(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "p2");
    }

    {
        std::unique_lock<std::mutex> lock(notifMutex);
        ASSERT_TRUE(notifCv.wait_for(lock, 2s, [&] {
            return gotJoin >= 1 && gotText >= 1 && gotStreamAdd >= 1 && gotDrop >= 1;
        })) << "join=" << gotJoin << " text=" << gotText
            << " add=" << gotStreamAdd << " drop=" << gotDrop;
    }

    // Destroy & clean shutdown
    {
        grpc::ClientContext ctx;
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Destroy(&ctx, framedag::Empty{}, &rep).ok());
    }
    listenCtx.TryCancel();
    listenThread.join();
    service.shutdown();
    server->Shutdown();
}

TEST(ConferenceAgentTest, FullOrchestrationWithClusterWebRtcAndMcu)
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

    // 2. WebRtcAgent
    framedag_webrtc::WebRtcAgentConfig rtcCfg;
    rtcCfg.internalIp = "127.0.0.1";
    rtcCfg.includeLoopback = true;
    framedag_webrtc::WebRtcAgentService rtcSvc(rtcCfg);
    int rtcPort = 0;
    grpc::ServerBuilder rtcB;
    rtcB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &rtcPort);
    rtcB.RegisterService(&rtcSvc);
    auto rtcServer = rtcB.BuildAndStart();
    ASSERT_NE(rtcServer, nullptr);

    // 3. AudioAgent
    framedag_audio::AudioAgentConfig audioCfg;
    audioCfg.internalIp = "127.0.0.1";
    framedag_audio::AudioAgentService audioSvc(audioCfg);
    int audioPort = 0;
    grpc::ServerBuilder aB;
    aB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &audioPort);
    aB.RegisterService(&audioSvc);
    auto audioServer = aB.BuildAndStart();
    ASSERT_NE(audioServer, nullptr);

    // 4. VideoAgent
    framedag_video::VideoAgentConfig videoCfg;
    videoCfg.internalIp = "127.0.0.1";
    videoCfg.defaultWidth = 320;
    videoCfg.defaultHeight = 160;
    videoCfg.defaultFramerate = 15;
    framedag_video::VideoAgentService videoSvc(videoCfg);
    int videoPort = 0;
    grpc::ServerBuilder vB;
    vB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &videoPort);
    vB.RegisterService(&videoSvc);
    auto videoServer = vB.BuildAndStart();
    ASSERT_NE(videoServer, nullptr);

    // Register media workers into ClusterManager
    auto cmStub = framedag::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(cmPort),
                            grpc::InsecureChannelCredentials()));
    auto registerWorker = [&](const std::string& id, const std::string& purpose, int p) {
        grpc::ClientContext ctx;
        framedag::cluster_manager::JoinInfo req;
        req.set_id(id);
        req.set_purpose(purpose);
        req.mutable_info()->set_ip("127.0.0.1");
        req.mutable_info()->set_grpcport(p);
        req.mutable_info()->set_maxload(1.0);
        req.mutable_info()->set_state(2);
        framedag::cluster_manager::JoinReply rep;
        ASSERT_TRUE(cmStub->Join(&ctx, req, &rep).ok());
    };
    registerWorker("rtc-1", "webrtc", rtcPort);
    registerWorker("aud-1", "audio", audioPort);
    registerWorker("vid-1", "video", videoPort);

    // 5. ConferenceAgent backed by ClusterManager
    framedag_conference::ConferenceAgentConfig confCfg;
    confCfg.clusterManagerAddress = "127.0.0.1:" + std::to_string(cmPort);
    confCfg.defaultMixViews = {"common"};
    framedag_conference::ConferenceAgentService confSvc(confCfg);
    int confPort = 0;
    grpc::ServerBuilder cB;
    cB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &confPort);
    cB.RegisterService(&confSvc);
    auto confServer = cB.BuildAndStart();
    ASSERT_NE(confServer, nullptr);

    auto confStub = framedag::conference_agent::ConferenceAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(confPort),
                            grpc::InsecureChannelCredentials()));

    // Listen for relayed SDP answer from WebRtcAgent
    std::mutex sdpMutex;
    std::condition_variable sdpCv;
    bool gotAnswer = false;
    grpc::ClientContext listenCtx;
    std::jthread listenThread([&] {
        framedag::IdRequest lreq;
        lreq.set_id("alice");
        auto reader = confStub->ListenToNotifications(&listenCtx, lreq);
        framedag::conference_agent::SignalingNotification n;
        while (reader->Read(&n)) {
            if (n.name() == "soac") {
                auto j = json::parse(n.data(), nullptr, false);
                if (!j.is_discarded() && j.contains("signaling") &&
                    j["signaling"].value("type", "") == "answer") {
                    std::scoped_lock lock(sdpMutex);
                    gotAnswer = true;
                    sdpCv.notify_all();
                }
            }
        }
    });
    std::this_thread::sleep_for(50ms);

    // Join triggers AudioAgent + VideoAgent mixer init
    framedag::conference_agent::JoinReply joinRep;
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::JoinRequest req;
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
        framedag::conference_agent::RoomPublish req;
        req.set_participantid("alice");
        req.set_streamid("alice-pub");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->set_transportid("tr-alice");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply rep;
        ASSERT_TRUE(confStub->Publish(&ctx, req, &rep).ok());
    }

    // Relay SDP offer through ConferenceAgent -> WebRtcAgent -> SDP answer notification
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::SignalingRequest req;
        req.set_id("tr-alice");
        req.mutable_signaling()->set_type("offer");
        req.mutable_signaling()->set_sdp(kTestVideoOfferSdp);
        framedag::SimpleReply rep;
        ASSERT_TRUE(confStub->OnSessionSignaling(&ctx, req, &rep).ok());
    }
    {
        std::unique_lock<std::mutex> lock(sdpMutex);
        ASSERT_TRUE(sdpCv.wait_for(lock, 5s, [&] {
            return gotAnswer;
        })) << "Did not receive relayed SDP answer from WebRtcAgent";
    }

    // Add alice-pub to common mix view (triggers real Audio/Video Agent AddInput + Linkup)
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ManageControlRequest req;
        req.set_id("alice-pub");
        req.add_commands(R"({"op":"add","path":"/info/inViews","value":"common"})");
        framedag::conference_agent::Stream rep;
        ASSERT_TRUE(confStub->ControlStream(&ctx, req, &rep).ok());
        ASSERT_EQ(rep.info().inviews_size(), 1);
        EXPECT_EQ(rep.info().inviews(0), "common");
    }

    // Subscribe to mixed stream (triggers VideoAgent::Generate + WebRtcAgent::Subscribe/Linkup)
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::RoomSubscribe req;
        req.set_participantid("alice");
        req.set_subscriptionid("alice-sub-mix");
        req.mutable_subinfo()->set_type("webrtc");
        req.mutable_subinfo()->set_transportid("tr-alice-sub");
        req.mutable_subinfo()->mutable_media()->mutable_video()->set_from("orch-room-common");
        framedag::SimpleReply rep;
        ASSERT_TRUE(confStub->Subscribe(&ctx, req, &rep).ok());
    }

    // Destroy & ordered shutdown
    {
        grpc::ClientContext ctx;
        framedag::SimpleReply rep;
        EXPECT_TRUE(confStub->Destroy(&ctx, framedag::Empty{}, &rep).ok());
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

TEST(ConferenceAgentTest, ValidationAndMissingResourceBranches)
{
    framedag_conference::ConferenceAgentConfig cfg;
    framedag_conference::ConferenceAgentService service(cfg);

    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);
    auto stub = framedag::conference_agent::ConferenceAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                            grpc::InsecureChannelCredentials()));

    // Join validation and query paths.
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::JoinRequest req;
        req.set_roomid("room-err");
        framedag::conference_agent::JoinReply rep;
        auto st = stub->Join(&ctx, req, &rep);
        EXPECT_EQ(st.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::JoinRequest req;
        req.set_roomid("room-err");
        req.mutable_participant()->set_id("p1");
        req.mutable_participant()->set_user("alice");
        req.mutable_participant()->set_role("presenter");
        framedag::conference_agent::JoinReply rep;
        ASSERT_TRUE(stub->Join(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.room().id(), "room-err");
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ParticipantsReply rep;
        ASSERT_TRUE(stub->GetParticipants(&ctx, framedag::Empty{}, &rep).ok());
        EXPECT_EQ(rep.result_size(), 1);
    }

    // Text sender missing, broadcast, and direct target paths.
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::TextRequest req;
        req.set_from("ghost");
        req.set_to("p1");
        req.set_message("hi");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->Text(&ctx, req, &rep).error_code(), grpc::StatusCode::NOT_FOUND);
    }
    for (const char* to : {"all", "p1", "ghost"}) {
        grpc::ClientContext ctx;
        framedag::conference_agent::TextRequest req;
        req.set_from("p1");
        req.set_to(to);
        req.set_message("hi");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Text(&ctx, req, &rep).ok());
    }

    // Publish/unpublish and missing participant branches.
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::RoomPublish req;
        req.set_participantid("missing");
        req.set_streamid("stream-missing");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->Publish(&ctx, req, &rep).error_code(), grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::RoomPublish req;
        req.set_participantid("p1");
        req.set_streamid("stream-err-1");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Publish(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::EndRequest req;
        req.set_sessionid("stream-err-1");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Unpublish(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::EndRequest req;
        req.set_sessionid("missing-stream");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Unpublish(&ctx, req, &rep).ok());
    }

    // Subscribe/unsubscribe and subscription OAM error branches.
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::RoomSubscribe req;
        req.set_participantid("missing");
        req.set_subscriptionid("sub-missing-pid");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->Subscribe(&ctx, req, &rep).error_code(), grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::RoomSubscribe req;
        req.set_participantid("p1");
        req.set_subscriptionid("sub-err-1");
        req.mutable_subinfo()->set_type("webrtc");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Subscribe(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::TypeRequest req;
        framedag::conference_agent::SubscriptionsReply rep;
        ASSERT_TRUE(stub->GetSubscriptions(&ctx, req, &rep).ok());
        EXPECT_GE(rep.result_size(), 1);
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-sub");
        framedag::conference_agent::Subscription rep;
        EXPECT_EQ(stub->GetSubscriptionInfo(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ManageControlRequest req;
        req.set_id("missing-sub");
        framedag::conference_agent::Subscription rep;
        EXPECT_EQ(stub->ControlSubscription(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ManageControlRequest req;
        req.set_id("sub-err-1");
        req.add_commands(R"({"op":"replace","path":"/media/video/status","value":"inactive"})");
        framedag::conference_agent::Subscription rep;
        ASSERT_TRUE(stub->ControlSubscription(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::EndRequest req;
        req.set_sessionid("missing-sub");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Unsubscribe(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::TypeRequest req;
        req.set_id("sub-err-1");
        req.set_type("webrtc");
        framedag::conference_agent::JoinReply rep;
        EXPECT_TRUE(stub->DeleteSubscription(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::TypeRequest req;
        framedag::conference_agent::JoinReply rep;
        EXPECT_TRUE(stub->DeleteSubscription(&ctx, req, &rep).ok());
    }

    // Stream/session control and lookup errors.
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-stream");
        framedag::conference_agent::Stream rep;
        EXPECT_EQ(stub->GetStreamInfo(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ManageControlRequest req;
        req.set_id("missing-stream");
        framedag::conference_agent::Stream rep;
        EXPECT_EQ(stub->ControlStream(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ControlRequest req;
        req.set_sessionid("missing-stream");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->StreamControl(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ControlRequest req;
        req.set_sessionid("missing-sub");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->SubscriptionControl(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-stream");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->DeleteStream(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-stream");
        framedag::AddressReply rep;
        EXPECT_EQ(stub->GetStreamInternalAddress(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::UpdateParticipantRequest creq;
        creq.set_participantid("missing-pid");
        framedag::conference_agent::Participant rep;
        EXPECT_EQ(stub->ControlParticipant(&ctx, creq, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
        grpc::ClientContext dctx;
        framedag::IdRequest req;
        req.set_id("missing-pid");
        EXPECT_EQ(stub->DropParticipant(&dctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }

    // SIP / WebTransport / cascade unsupported or missing-resource branches.
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::SipCallsReply rep;
        EXPECT_TRUE(stub->GetSipCalls(&ctx, framedag::Empty{}, &rep).ok());
        EXPECT_EQ(rep.result_size(), 0);
    }
    {
        grpc::ClientContext getCtx;
        framedag::IdRequest req;
        req.set_id("sip-missing");
        framedag::conference_agent::SipCall rep;
        EXPECT_EQ(stub->GetSipCall(&getCtx, req, &rep).error_code(),
                  grpc::StatusCode::UNAVAILABLE);
        grpc::ClientContext makeCtx;
        framedag::conference_agent::MakeSipCallRequest mreq;
        mreq.set_peer("sip:peer@example.com");
        EXPECT_EQ(stub->makeSipCall(&makeCtx, mreq, &rep).error_code(),
                  grpc::StatusCode::UNAVAILABLE);
        grpc::ClientContext endCtx;
        framedag::SimpleReply srep;
        EXPECT_EQ(stub->endSipCall(&endCtx, req, &srep).error_code(),
                  grpc::StatusCode::UNAVAILABLE);
        grpc::ClientContext ctrlCtx;
        framedag::conference_agent::ManageControlRequest creq;
        creq.set_id("sip-missing");
        EXPECT_EQ(stub->controlSipCall(&ctrlCtx, creq, &rep).error_code(),
                  grpc::StatusCode::UNIMPLEMENTED);
    }
    {
        framedag::conference_agent::TokenInfo req;
        grpc::ClientContext validateCtx;
        framedag::conference_agent::TokenInfo rep;
        EXPECT_EQ(stub->ValidateWebTransportToken(&validateCtx, req, &rep).error_code(),
                  grpc::StatusCode::UNIMPLEMENTED);
        grpc::ClientContext postCtx;
        framedag::SimpleReply srep;
        EXPECT_EQ(stub->PostWebTransportTokenResult(&postCtx, req, &srep).error_code(),
                  grpc::StatusCode::UNIMPLEMENTED);
    }
    {
        grpc::ClientContext startCtx;
        framedag::conference_agent::CascadeRequest req;
        framedag::conference_agent::CascadeInfo rep;
        EXPECT_EQ(stub->StartCascade(&startCtx, req, &rep).error_code(),
                  grpc::StatusCode::INVALID_ARGUMENT);
        grpc::ClientContext stopCtx;
        framedag::IdRequest idreq;
        idreq.set_id("missing-cascade");
        framedag::SimpleReply srep;
        EXPECT_EQ(stub->StopCascade(&stopCtx, idreq, &srep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
        grpc::ClientContext listCtx;
        framedag::conference_agent::CascadesReply crep;
        EXPECT_TRUE(stub->GetCascades(&listCtx, framedag::Empty{}, &crep).ok());
        grpc::ClientContext streamsCtx;
        framedag::conference_agent::StreamsReply srep2;
        EXPECT_TRUE(stub->GetStreams(&streamsCtx, framedag::Empty{}, &srep2).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::ServerSubRequest req;
        req.set_roomid("room-err");
        req.mutable_subinfo()->set_type("recording");
        framedag::conference_agent::Subscription rep;
        EXPECT_EQ(stub->AddServerSideSubscription(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::INVALID_ARGUMENT);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::StreamingInRequest req;
        req.set_roomid("room-err");
        req.mutable_pubinfo()->set_type("streaming");
        req.mutable_pubinfo()->mutable_connection()->set_url("rtsp://127.0.0.1/x");
        framedag::conference_agent::Stream rep;
        EXPECT_EQ(stub->AddStreamingIn(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::UNAVAILABLE);
    }
    {
        grpc::ClientContext ctx;
        framedag::conference_agent::SignalingRequest req;
        req.set_id("missing-transport");
        req.mutable_signaling()->set_type("offer");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->OnSessionSignaling(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Destroy(&ctx, framedag::Empty{}, &rep).ok());
    }

    service.shutdown();
    server->Shutdown();
}

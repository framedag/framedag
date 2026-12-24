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
#include "MediaHubService.h"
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

TEST(MediaHubTest, MediaSessionStateOamAndNotifications)
{
    framedag_media_hub::MediaHubConfig cfg;
    framedag_media_hub::MediaHubService service(cfg);

    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);

    auto stub = framedag::media_hub::MediaHub::NewStub(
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
        framedag::media_hub::SignalingNotification n;
        while (reader->Read(&n)) {
            std::scoped_lock lock(notifMutex);
            if (n.name() == "endpoint") {
                auto j = json::parse(n.data(), nullptr, false);
                if (!j.is_discarded() && j.value("action", "") == "join") ++gotJoin;
                if (!j.is_discarded() && j.value("action", "") == "drop") ++gotDrop;
            } else if (n.name() == "text") {
                ++gotText;
            } else if (n.name() == "media_stream") {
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
        framedag::media_hub::AttachEndpointRequest req;
        req.set_sessionid("session-1");
        req.mutable_endpoint()->set_id(pid);
        req.mutable_endpoint()->set_user(std::string("user-") + pid);
        req.mutable_endpoint()->set_role("presenter");
        framedag::media_hub::AttachEndpointReply rep;
        ASSERT_TRUE(stub->AttachEndpoint(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.session().id(), "session-1");
    }

    // Text p2 -> p1
    {
        grpc::ClientContext ctx;
        framedag::media_hub::TextRequest req;
        req.set_from("p2");
        req.set_to("p1");
        req.set_message("hello");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Text(&ctx, req, &rep).ok());
    }

    // Publish forward stream
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionPublish req;
        req.set_endpointid("p1");
        req.set_mediastreamid("stream-1");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Publish(&ctx, req, &rep).ok());
    }

    // Subscribe p2 -> stream-1
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionSubscribe req;
        req.set_endpointid("p2");
        req.set_mediasubscriptionid("sub-1");
        req.mutable_subinfo()->set_type("webrtc");
        req.mutable_subinfo()->mutable_media()->mutable_video()->set_from("stream-1");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Subscribe(&ctx, req, &rep).ok());
    }

    // OAM ControlEndpoint revokes video publish permission
    {
        grpc::ClientContext ctx;
        framedag::media_hub::UpdateEndpointRequest req;
        req.set_endpointid("p2");
        req.set_jsonpatch(R"([{"op":"replace","path":"/permission/publish/video","value":false}])");
        framedag::media_hub::Endpoint rep;
        ASSERT_TRUE(stub->ControlEndpoint(&ctx, req, &rep).ok());
        EXPECT_FALSE(rep.permission().publish().video());
    }

    // OAM ControlMediaStream pauses video
    {
        grpc::ClientContext ctx;
        framedag::media_hub::ManageControlRequest req;
        req.set_id("stream-1");
        req.add_commands(R"({"op":"replace","path":"/media/video/status","value":"inactive"})");
        framedag::media_hub::MediaStream rep;
        ASSERT_TRUE(stub->ControlMediaStream(&ctx, req, &rep).ok());
        ASSERT_EQ(rep.media().tracks_size(), 1);
        EXPECT_EQ(rep.media().tracks(0).status(), "inactive");
    }

    // Drop p2
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("p2");
        framedag::media_hub::Endpoint rep;
        ASSERT_TRUE(stub->DropEndpoint(&ctx, req, &rep).ok());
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
        EXPECT_TRUE(stub->DestroyMediaSession(&ctx, framedag::Empty{}, &rep).ok());
    }
    listenCtx.TryCancel();
    listenThread.join();
    service.shutdown();
    server->Shutdown();
}

TEST(MediaHubTest, FullOrchestrationWithClusterWebRtcAndMcu)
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

    // 5. MediaHub backed by ClusterManager
    framedag_media_hub::MediaHubConfig confCfg;
    confCfg.clusterManagerAddress = "127.0.0.1:" + std::to_string(cmPort);
    confCfg.defaultMixViews = {"common"};
    framedag_media_hub::MediaHubService confSvc(confCfg);
    int confPort = 0;
    grpc::ServerBuilder cB;
    cB.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &confPort);
    cB.RegisterService(&confSvc);
    auto confServer = cB.BuildAndStart();
    ASSERT_NE(confServer, nullptr);

    auto confStub = framedag::media_hub::MediaHub::NewStub(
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
        framedag::media_hub::SignalingNotification n;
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
    framedag::media_hub::AttachEndpointReply joinRep;
    {
        grpc::ClientContext ctx;
        framedag::media_hub::AttachEndpointRequest req;
        req.set_sessionid("orch-session");
        req.mutable_endpoint()->set_id("alice");
        req.mutable_endpoint()->set_user("Alice");
        req.mutable_endpoint()->set_role("presenter");
        ASSERT_TRUE(confStub->AttachEndpoint(&ctx, req, &joinRep).ok());
        ASSERT_EQ(joinRep.session().mediastreams_size(), 1);
        EXPECT_EQ(joinRep.session().mediastreams(0).type(), "mixed");
        EXPECT_EQ(joinRep.session().mediastreams(0).id(), "orch-session-common");
    }

    // Publish triggers real WebRtcAgent CreateTransport + Publish
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionPublish req;
        req.set_endpointid("alice");
        req.set_mediastreamid("alice-pub");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->set_transportid("tr-alice");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply rep;
        ASSERT_TRUE(confStub->Publish(&ctx, req, &rep).ok());
    }

    // Relay SDP offer through MediaHub -> WebRtcAgent -> SDP answer notification
    {
        grpc::ClientContext ctx;
        framedag::media_hub::SignalingRequest req;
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
        framedag::media_hub::ManageControlRequest req;
        req.set_id("alice-pub");
        req.add_commands(R"({"op":"add","path":"/info/inViews","value":"common"})");
        framedag::media_hub::MediaStream rep;
        ASSERT_TRUE(confStub->ControlMediaStream(&ctx, req, &rep).ok());
        ASSERT_EQ(rep.info().inviews_size(), 1);
        EXPECT_EQ(rep.info().inviews(0), "common");
    }

    // Subscribe to mixed stream (triggers VideoAgent::Generate + WebRtcAgent::Subscribe/Linkup)
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionSubscribe req;
        req.set_endpointid("alice");
        req.set_mediasubscriptionid("alice-sub-mix");
        req.mutable_subinfo()->set_type("webrtc");
        req.mutable_subinfo()->set_transportid("tr-alice-sub");
        req.mutable_subinfo()->mutable_media()->mutable_video()->set_from("orch-session-common");
        framedag::SimpleReply rep;
        ASSERT_TRUE(confStub->Subscribe(&ctx, req, &rep).ok());
    }

    // Destroy & ordered shutdown
    {
        grpc::ClientContext ctx;
        framedag::SimpleReply rep;
        EXPECT_TRUE(confStub->DestroyMediaSession(&ctx, framedag::Empty{}, &rep).ok());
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

TEST(MediaHubTest, ValidationAndMissingResourceBranches)
{
    framedag_media_hub::MediaHubConfig cfg;
    framedag_media_hub::MediaHubService service(cfg);

    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);
    auto stub = framedag::media_hub::MediaHub::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                            grpc::InsecureChannelCredentials()));

    // Join validation and query paths.
    {
        grpc::ClientContext ctx;
        framedag::media_hub::AttachEndpointRequest req;
        req.set_sessionid("session-err");
        framedag::media_hub::AttachEndpointReply rep;
        auto st = stub->AttachEndpoint(&ctx, req, &rep);
        EXPECT_EQ(st.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::AttachEndpointRequest req;
        req.set_sessionid("session-err");
        req.mutable_endpoint()->set_id("p1");
        req.mutable_endpoint()->set_user("alice");
        req.mutable_endpoint()->set_role("presenter");
        framedag::media_hub::AttachEndpointReply rep;
        ASSERT_TRUE(stub->AttachEndpoint(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.session().id(), "session-err");
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::EndpointsReply rep;
        ASSERT_TRUE(stub->GetEndpoints(&ctx, framedag::Empty{}, &rep).ok());
        EXPECT_EQ(rep.result_size(), 1);
    }

    // Text sender missing, broadcast, and direct target paths.
    {
        grpc::ClientContext ctx;
        framedag::media_hub::TextRequest req;
        req.set_from("ghost");
        req.set_to("p1");
        req.set_message("hi");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->Text(&ctx, req, &rep).error_code(), grpc::StatusCode::NOT_FOUND);
    }
    for (const char* to : {"all", "p1", "ghost"}) {
        grpc::ClientContext ctx;
        framedag::media_hub::TextRequest req;
        req.set_from("p1");
        req.set_to(to);
        req.set_message("hi");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Text(&ctx, req, &rep).ok());
    }

    // Publish/unpublish and missing endpoint branches.
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionPublish req;
        req.set_endpointid("missing");
        req.set_mediastreamid("stream-missing");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->Publish(&ctx, req, &rep).error_code(), grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionPublish req;
        req.set_endpointid("p1");
        req.set_mediastreamid("stream-err-1");
        req.mutable_pubinfo()->set_type("webrtc");
        req.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Publish(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::EndRequest req;
        req.set_targetid("stream-err-1");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Unpublish(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::EndRequest req;
        req.set_targetid("missing-stream");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Unpublish(&ctx, req, &rep).ok());
    }

    // Subscribe/unsubscribe and mediaSubscription OAM error branches.
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionSubscribe req;
        req.set_endpointid("missing");
        req.set_mediasubscriptionid("sub-missing-pid");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->Subscribe(&ctx, req, &rep).error_code(), grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaSessionSubscribe req;
        req.set_endpointid("p1");
        req.set_mediasubscriptionid("sub-err-1");
        req.mutable_subinfo()->set_type("webrtc");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Subscribe(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::TypeRequest req;
        framedag::media_hub::MediaSubscriptionsReply rep;
        ASSERT_TRUE(stub->GetMediaSubscriptions(&ctx, req, &rep).ok());
        EXPECT_GE(rep.result_size(), 1);
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-sub");
        framedag::media_hub::MediaSubscription rep;
        EXPECT_EQ(stub->GetMediaSubscriptionInfo(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::ManageControlRequest req;
        req.set_id("missing-sub");
        framedag::media_hub::MediaSubscription rep;
        EXPECT_EQ(stub->ControlMediaSubscription(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::ManageControlRequest req;
        req.set_id("sub-err-1");
        req.add_commands(R"({"op":"replace","path":"/media/video/status","value":"inactive"})");
        framedag::media_hub::MediaSubscription rep;
        ASSERT_TRUE(stub->ControlMediaSubscription(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::EndRequest req;
        req.set_targetid("missing-sub");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->Unsubscribe(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::TypeRequest req;
        req.set_id("sub-err-1");
        req.set_type("webrtc");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->DeleteMediaSubscription(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::TypeRequest req;
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->DeleteMediaSubscription(&ctx, req, &rep).ok());
    }

    // MediaStream/session control and lookup errors.
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-stream");
        framedag::media_hub::MediaStream rep;
        EXPECT_EQ(stub->GetMediaStreamInfo(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::ManageControlRequest req;
        req.set_id("missing-stream");
        framedag::media_hub::MediaStream rep;
        EXPECT_EQ(stub->ControlMediaStream(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::ControlRequest req;
        req.set_targetid("missing-stream");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->MediaStreamControl(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::ControlRequest req;
        req.set_targetid("missing-sub");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->MediaSubscriptionControl(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-stream");
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->DeleteMediaStream(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-stream");
        framedag::AddressReply rep;
        EXPECT_EQ(stub->GetMediaStreamInternalAddress(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::UpdateEndpointRequest creq;
        creq.set_endpointid("missing-pid");
        framedag::media_hub::Endpoint rep;
        EXPECT_EQ(stub->ControlEndpoint(&ctx, creq, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
        grpc::ClientContext dctx;
        framedag::IdRequest req;
        req.set_id("missing-pid");
        EXPECT_EQ(stub->DropEndpoint(&dctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }

    // SIP / WebTransport / cascade unsupported or missing-resource branches.
    {
        grpc::ClientContext ctx;
        framedag::media_hub::SipCallsReply rep;
        EXPECT_TRUE(stub->GetSipCalls(&ctx, framedag::Empty{}, &rep).ok());
        EXPECT_EQ(rep.result_size(), 0);
    }
    {
        grpc::ClientContext getCtx;
        framedag::IdRequest req;
        req.set_id("sip-missing");
        framedag::media_hub::SipCall rep;
        EXPECT_EQ(stub->GetSipCall(&getCtx, req, &rep).error_code(),
                  grpc::StatusCode::UNAVAILABLE);
        grpc::ClientContext makeCtx;
        framedag::media_hub::MakeSipCallRequest mreq;
        mreq.set_peer("sip:peer@example.com");
        EXPECT_EQ(stub->makeSipCall(&makeCtx, mreq, &rep).error_code(),
                  grpc::StatusCode::UNAVAILABLE);
        grpc::ClientContext endCtx;
        framedag::SimpleReply srep;
        EXPECT_EQ(stub->endSipCall(&endCtx, req, &srep).error_code(),
                  grpc::StatusCode::UNAVAILABLE);
        grpc::ClientContext ctrlCtx;
        framedag::media_hub::ManageControlRequest creq;
        creq.set_id("sip-missing");
        EXPECT_EQ(stub->controlSipCall(&ctrlCtx, creq, &rep).error_code(),
                  grpc::StatusCode::UNIMPLEMENTED);
    }
    {
        framedag::media_hub::TokenInfo req;
        grpc::ClientContext validateCtx;
        framedag::media_hub::TokenInfo rep;
        EXPECT_EQ(stub->ValidateWebTransportToken(&validateCtx, req, &rep).error_code(),
                  grpc::StatusCode::UNIMPLEMENTED);
        grpc::ClientContext postCtx;
        framedag::SimpleReply srep;
        EXPECT_EQ(stub->PostWebTransportTokenResult(&postCtx, req, &srep).error_code(),
                  grpc::StatusCode::UNIMPLEMENTED);
    }
    {
        grpc::ClientContext startCtx;
        framedag::media_hub::CascadeRequest req;
        framedag::media_hub::CascadeInfo rep;
        EXPECT_EQ(stub->StartCascade(&startCtx, req, &rep).error_code(),
                  grpc::StatusCode::INVALID_ARGUMENT);
        grpc::ClientContext stopCtx;
        framedag::IdRequest idreq;
        idreq.set_id("missing-cascade");
        framedag::SimpleReply srep;
        EXPECT_EQ(stub->StopCascade(&stopCtx, idreq, &srep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
        grpc::ClientContext listCtx;
        framedag::media_hub::CascadesReply crep;
        EXPECT_TRUE(stub->GetCascades(&listCtx, framedag::Empty{}, &crep).ok());
        grpc::ClientContext streamsCtx;
        framedag::media_hub::MediaStreamsReply srep2;
        EXPECT_TRUE(stub->GetMediaStreams(&streamsCtx, framedag::Empty{}, &srep2).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::ServerMediaSubscriptionRequest req;
        req.set_sessionid("session-err");
        req.mutable_subinfo()->set_type("recording");
        framedag::media_hub::MediaSubscription rep;
        EXPECT_EQ(stub->AddServerSideMediaSubscription(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::INVALID_ARGUMENT);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::MediaStreamingInRequest req;
        req.set_sessionid("session-err");
        req.mutable_pubinfo()->set_type("streaming");
        req.mutable_pubinfo()->mutable_connection()->set_url("rtsp://127.0.0.1/x");
        framedag::media_hub::MediaStream rep;
        EXPECT_EQ(stub->AddMediaStreamingIn(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::UNAVAILABLE);
    }
    {
        grpc::ClientContext ctx;
        framedag::media_hub::SignalingRequest req;
        req.set_id("missing-transport");
        req.mutable_signaling()->set_type("offer");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->OnSessionSignaling(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }
    {
        grpc::ClientContext ctx;
        framedag::SimpleReply rep;
        EXPECT_TRUE(stub->DestroyMediaSession(&ctx, framedag::Empty{}, &rep).ok());
    }

    service.shutdown();
    server->Shutdown();
}

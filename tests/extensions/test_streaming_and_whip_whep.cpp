// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>
#include <grpcpp/grpcpp.h>

extern "C" {
#include <libavformat/avformat.h>
}

#include <AudioAgentService.h>
#include "../support/TestNet.h"
#include <CliParse.h>
#include <ClusterManagerService.h>
#include <ConferenceAgentService.h>
#include <FFmpegFrameEncoder.h>
#include <I420Buffer.h>
#include <ManagementApiServer.h>
#include <MediaRecorder.h>
#include <PortalServer.h>
#include <StreamingAgentService.h>
#include <VideoAgentService.h>
#include <WebRtcAgentService.h>
#include <internal/InternalClient.h>
#include <internal/InternalServer.h>


using namespace std::chrono_literals;
using namespace framedag_base;

namespace {

class DummyServerListener final : public InternalServer::Listener {
public:
    void onConnected(const std::string&) override {}
    void onDisconnected(const std::string&) override {}
};

class DummyClientListener final : public InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

class RelaySource final : public FrameSource, public FrameDestination {
public:
    void onFrame(const Frame& f) override { deliverFrame(f); }
};

class CountingDest final : public FrameDestination {
public:
    std::atomic<int> videoCount{0};
    std::atomic<int> audioCount{0};
    void onFrame(const Frame& f) override
    {
        if (f.format == FRAME_FORMAT_H264 || f.format == FRAME_FORMAT_VP8) {
            videoCount.fetch_add(1, std::memory_order_relaxed);
        } else if (f.format == FRAME_FORMAT_OPUS || f.format == FRAME_FORMAT_PCMU) {
            audioCount.fetch_add(1, std::memory_order_relaxed);
        }
    }
};

std::shared_ptr<I420Buffer> makePattern(int w, int h, uint8_t seed)
{
    auto buf = I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        std::memset(buf->MutableDataY() + y * buf->StrideY(),
                    static_cast<uint8_t>((y + seed) & 0xFF), static_cast<size_t>(w));
    }
    for (int y = 0; y < h / 2; ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), 128, static_cast<size_t>(w / 2));
        std::memset(buf->MutableDataV() + y * buf->StrideV(), 128, static_cast<size_t>(w / 2));
    }
    return buf;
}

std::string startGrpcServer(grpc::Service* svc, std::unique_ptr<grpc::Server>& outServer)
{
    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(svc);
    outServer = builder.BuildAndStart();
    return "127.0.0.1:" + std::to_string(port);
}

framedag_test::HttpResponseData sendHttp(uint16_t port,
                                            std::string_view method,
                                            const std::string& target,
                                            const std::string& contentType,
                                            const std::string& body)
{
    std::vector<std::pair<std::string, std::string>> headers;
    if (!contentType.empty()) {
        headers.emplace_back("Content-Type", contentType);
    }
    return framedag_test::httpRequest(port, method, target, body, headers);
}

std::string makeOfferSdp(const std::string& direction)
{
    return "v=0\r\n"
           "o=- 42 2 IN IP4 127.0.0.1\r\n"
           "s=-\r\n"
           "t=0 0\r\n"
           "a=group:BUNDLE 0 1\r\n"
           "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
           "c=IN IP4 0.0.0.0\r\n"
           "a=ice-ufrag:testufrag1\r\n"
           "a=ice-pwd:testpassword1234567890\r\n"
           "a=fingerprint:sha-256 00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n"
           "a=setup:actpass\r\n"
           "a=mid:0\r\n"
           "a=" + direction + "\r\n"
           "a=rtcp-mux\r\n"
           "a=rtpmap:111 opus/48000/2\r\n"
           "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
           "c=IN IP4 0.0.0.0\r\n"
           "a=ice-ufrag:testufrag1\r\n"
           "a=ice-pwd:testpassword1234567890\r\n"
           "a=fingerprint:sha-256 00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n"
           "a=setup:actpass\r\n"
           "a=mid:1\r\n"
           "a=" + direction + "\r\n"
           "a=rtcp-mux\r\n"
           "a=rtpmap:96 VP8/90000\r\n";
}

} // namespace

TEST(StreamingAndWhipWhepTest, HlsFlvEgressAndDemuxIngress)
{
    DummyServerListener srvListener;
    InternalServer mediaServer("tcp", 0, 0, &srvListener);
    RelaySource h264Src;
    mediaServer.addSource("live_h264", &h264Src);

    framedag_streaming::StreamingAgentService streamSvc;
    std::unique_ptr<grpc::Server> streamServer;
    const std::string streamAddr = startGrpcServer(&streamSvc, streamServer);
    auto stub = framedag::streaming_agent::StreamingAgent::NewStub(
        grpc::CreateChannel(streamAddr, grpc::InsecureChannelCredentials()));

    const std::string flvPath = "/tmp/framedag_ext_stream.flv";
    const std::string hlsDir = "/tmp/framedag_ext_hls";
    const std::string hlsPath = hlsDir + "/live.m3u8";
    std::remove(flvPath.c_str());
    std::error_code ec;
    std::filesystem::remove_all(hlsDir, ec);
    std::filesystem::create_directories(hlsDir, ec);

    // 1. Start FLV + HLS egress sessions
    {
        grpc::ClientContext ctx1, ctx2;
        framedag::streaming_agent::StreamingOutRequest r1, r2;
        r1.set_id("out_flv");
        r1.set_url(flvPath);
        r1.set_format("flv");
        r1.mutable_videosource()->set_id("live_h264");
        r1.mutable_videosource()->set_ip("127.0.0.1");
        r1.mutable_videosource()->set_port(static_cast<int32_t>(mediaServer.getListeningPort()));

        r2.set_id("out_hls");
        r2.set_url(hlsPath);
        r2.set_format("hls");
        r2.set_hlstime(1);
        r2.set_hlslistsize(5);
        r2.mutable_videosource()->set_id("live_h264");
        r2.mutable_videosource()->set_ip("127.0.0.1");
        r2.mutable_videosource()->set_port(static_cast<int32_t>(mediaServer.getListeningPort()));

        framedag::streaming_agent::StreamingSessionInfo rep1, rep2;
        ASSERT_TRUE(stub->StartStreamingOut(&ctx1, r1, &rep1).ok());
        ASSERT_TRUE(stub->StartStreamingOut(&ctx2, r2, &rep2).ok());
        EXPECT_EQ(rep1.format(), "flv");
        EXPECT_EQ(rep2.format(), "hls");
    }

    std::this_thread::sleep_for(150ms);

    FFmpegFrameEncoder enc(FRAME_FORMAT_H264);
    const int32_t sid = enc.generateStream(160, 120, 15, 300, 1, &h264Src);
    ASSERT_GT(sid, 0);
    for (int i = 0; i < 8; ++i) {
        auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 19));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000 + 90000)};
        Frame vf{};
        vf.format = FRAME_FORMAT_I420;
        vf.payload = reinterpret_cast<uint8_t*>(&raw);
        vf.timeStamp = raw.timestamp;
        vf.additionalInfo.video.width = 160;
        vf.additionalInfo.video.height = 120;
        enc.onFrame(vf);
        std::this_thread::sleep_for(15ms);
    }
    enc.degenerateStream(sid);
    std::this_thread::sleep_for(150ms);

    {
        grpc::ClientContext c1, c2;
        framedag::IdRequest id1, id2;
        id1.set_id("out_flv");
        id2.set_id("out_hls");
        framedag::SimpleReply sr;
        ASSERT_TRUE(stub->StopStreamingOut(&c1, id1, &sr).ok());
        ASSERT_TRUE(stub->StopStreamingOut(&c2, id2, &sr).ok());
    }

    EXPECT_TRUE(std::filesystem::exists(flvPath));
    EXPECT_GT(std::filesystem::file_size(flvPath), 0u);
    EXPECT_TRUE(std::filesystem::exists(hlsPath));

    // 2. StreamingIn demux from the generated FLV file -> InternalServer -> InternalClient
    {
        grpc::ClientContext ctx;
        framedag::streaming_agent::StreamingInAgentRequest req;
        req.set_id("in_flv_1");
        req.set_url(flvPath);
        req.set_enableaudio(false);
        req.set_enablevideo(true);
        framedag::streaming_agent::StreamingSessionInfo rep;
        ASSERT_TRUE(stub->StartStreamingIn(&ctx, req, &rep).ok());
        EXPECT_TRUE(rep.hasvideo());
        EXPECT_EQ(rep.videocodec(), "h264");

        DummyClientListener cliListener;
        CountingDest dest;
        InternalClient client("in_flv_1", "tcp", rep.internalip(),
                              static_cast<unsigned int>(rep.internalport()), &cliListener);
        client.addVideoDestination(&dest);

        for (int i = 0; i < 30 && dest.videoCount.load() == 0; ++i) {
            std::this_thread::sleep_for(20ms);
        }
        EXPECT_GT(dest.videoCount.load(), 0);
        client.removeVideoDestination(&dest);

        grpc::ClientContext sctx;
        framedag::IdRequest sreq;
        sreq.set_id("in_flv_1");
        framedag::SimpleReply srep;
        ASSERT_TRUE(stub->StopStreamingIn(&sctx, sreq, &srep).ok());
    }

    std::remove(flvPath.c_str());
    std::filesystem::remove_all(hlsDir, ec);
    streamSvc.shutdown();
    streamServer->Shutdown();
}

TEST(StreamingAndWhipWhepTest, WhipAndWhepHttpSignalingLifecycle)
{
    framedag_cluster::ClusterManagerConfig cmCfg;
    cmCfg.checkAlivePeriodMs = 1000;
    cmCfg.checkAliveCount = 3;
    framedag_cluster::ClusterManagerService cmSvc(cmCfg);
    std::unique_ptr<grpc::Server> cmServer;
    const std::string cmAddr = startGrpcServer(&cmSvc, cmServer);

    framedag_webrtc::WebRtcAgentConfig rtcCfg;
    rtcCfg.internalIp = "127.0.0.1";
    framedag_webrtc::WebRtcAgentService rtcSvc(rtcCfg);
    std::unique_ptr<grpc::Server> rtcServer;
    const std::string rtcAddr = startGrpcServer(&rtcSvc, rtcServer);

    framedag_conference::ConferenceAgentConfig confCfg;
    confCfg.clusterManagerAddress = cmAddr;
    confCfg.webrtcAgentAddress = rtcAddr;
    confCfg.defaultMixViews.clear();
    framedag_conference::ConferenceAgentService confSvc(confCfg);
    std::unique_ptr<grpc::Server> confServer;
    const std::string confAddr = startGrpcServer(&confSvc, confServer);

    const auto confPortOffset = confAddr.rfind(':');
    ASSERT_NE(confPortOffset, std::string::npos);
    const auto confPortOpt = framedag_common::parseNumber<uint16_t>(
        std::string_view(confAddr).substr(confPortOffset + 1));
    ASSERT_TRUE(confPortOpt.has_value());
    const uint16_t confPort = *confPortOpt;
    {
        auto cmStub = framedag::cluster_manager::ClusterManager::NewStub(
            grpc::CreateChannel(cmAddr, grpc::InsecureChannelCredentials()));
        grpc::ClientContext ctx;
        framedag::cluster_manager::JoinInfo j;
        j.set_id("conf-whip-1");
        j.set_purpose("conference");
        j.mutable_info()->set_ip("127.0.0.1");
        j.mutable_info()->set_grpcport(confPort);
        j.mutable_info()->set_maxload(1.0);
        j.mutable_info()->set_state(2);
        framedag::cluster_manager::JoinReply jr;
        ASSERT_TRUE(cmStub->Join(&ctx, j, &jr).ok());
    }

    framedag_portal::PortalConfig pCfg;
    pCfg.wsIp = "127.0.0.1";
    pCfg.wsPort = 0;
    pCfg.clusterManagerAddress = cmAddr;
    pCfg.conferenceAddress = confAddr;
    framedag_portal::PortalServer portal(pCfg);
    ASSERT_TRUE(portal.start());
    const uint16_t port = portal.listeningPort();

    // OPTIONS CORS preflight
    auto optRes = sendHttp(port, "OPTIONS", "/whip/room-whip", "", "");
    EXPECT_EQ(optRes.status, 204);
    EXPECT_EQ(optRes.header("Access-Control-Allow-Origin"), "*");

    // POST /whip/room-whip
    auto whipRes = sendHttp(port, "POST", "/whip/room-whip",
                            "application/sdp", makeOfferSdp("sendonly"));
    ASSERT_EQ(whipRes.status, 201) << "err=" << whipRes.error << " body=" << whipRes.body;
    EXPECT_EQ(whipRes.header("Content-Type"), "application/sdp");
    const std::string whipLoc = whipRes.header("Location");
    EXPECT_TRUE(whipLoc.starts_with("/whip/resource/"));
    EXPECT_NE(whipRes.body.find("v=0"), std::string::npos);

    // PATCH Trickle ICE
    auto patchRes = sendHttp(port, "PATCH", whipLoc,
                             "application/trickle-ice-sdpfrag",
                             "a=mid:0\r\na=end-of-candidates\r\n");
    EXPECT_EQ(patchRes.status, 204);

    // POST /whep/room-whip
    auto whepRes = sendHttp(port, "POST", "/whep/room-whip",
                            "application/sdp", makeOfferSdp("recvonly"));
    ASSERT_EQ(whepRes.status, 201) << whepRes.body;
    const std::string whepLoc = whepRes.header("Location");
    EXPECT_TRUE(whepLoc.starts_with("/whep/resource/"));
    EXPECT_NE(whepRes.body.find("v=0"), std::string::npos);

    // DELETE both resources
    auto delWhep = sendHttp(port, "DELETE", whepLoc, "", "");
    EXPECT_EQ(delWhep.status, 200);
    auto delWhip = sendHttp(port, "DELETE", whipLoc, "", "");
    EXPECT_EQ(delWhip.status, 200);

    portal.stop();
    confSvc.shutdown();
    confServer->Shutdown();
    rtcSvc.shutdown();
    rtcServer->Shutdown();
    cmSvc.shutdown();
    cmServer->Shutdown();
}

TEST(StreamingAndWhipWhepTest, StreamingAgentValidationAndLifecycleErrors)
{
    framedag_streaming::StreamingAgentConfig cfg;
    cfg.internalIp = "127.0.0.1";
    framedag_streaming::StreamingAgentService svc(cfg);
    std::unique_ptr<grpc::Server> server;
    const std::string addr = startGrpcServer(&svc, server);
    auto stub = framedag::streaming_agent::StreamingAgent::NewStub(
        grpc::CreateChannel(addr, grpc::InsecureChannelCredentials()));

    // Address & initial list.
    {
        grpc::ClientContext ctx;
        framedag::AddressReply rep;
        ASSERT_TRUE(stub->GetInternalAddress(&ctx, framedag::Empty{}, &rep).ok());
        EXPECT_EQ(rep.ip(), "127.0.0.1");
        EXPECT_GT(rep.port(), 0);
    }
    {
        grpc::ClientContext ctx;
        framedag::streaming_agent::StreamingSessionList rep;
        ASSERT_TRUE(stub->ListSessions(&ctx, framedag::Empty{}, &rep).ok());
        EXPECT_EQ(rep.sessions_size(), 0);
    }

    // Streaming-out validation and single-source lifecycle.
    {
        grpc::ClientContext ctx;
        framedag::streaming_agent::StreamingOutRequest req;
        framedag::streaming_agent::StreamingSessionInfo rep;
        EXPECT_EQ(stub->StartStreamingOut(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::INVALID_ARGUMENT);
    }
    {
        grpc::ClientContext ctx;
        framedag::streaming_agent::StreamingOutRequest req;
        req.set_url("/tmp/framedag_stream_invalid_src.flv");
        req.set_format("flv");
        framedag::streaming_agent::StreamingSessionInfo rep;
        EXPECT_EQ(stub->StartStreamingOut(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::INVALID_ARGUMENT);
    }
    {
        grpc::ClientContext ctx;
        framedag::streaming_agent::StreamingOutRequest req;
        req.set_id("sout-life");
        req.set_url("/tmp/framedag_stream_life.flv");
        req.set_format("flv");
        req.mutable_audiosource()->set_id("a-src");
        req.mutable_audiosource()->set_ip("127.0.0.1");
        req.mutable_audiosource()->set_port(41000);
        req.mutable_videosource()->set_id("v-src");
        req.mutable_videosource()->set_ip("127.0.0.1");
        req.mutable_videosource()->set_port(41001);
        framedag::streaming_agent::StreamingSessionInfo rep;
        ASSERT_TRUE(stub->StartStreamingOut(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "sout-life");
        EXPECT_EQ(rep.direction(), "out");
        EXPECT_EQ(rep.url(), "/tmp/framedag_stream_life.flv");
        EXPECT_TRUE(rep.hasaudio());
        EXPECT_TRUE(rep.hasvideo());
        grpc::ClientContext lctx;
        framedag::streaming_agent::StreamingSessionList lrep;
        ASSERT_TRUE(stub->ListSessions(&lctx, framedag::Empty{}, &lrep).ok());
        ASSERT_EQ(lrep.sessions_size(), 1);
        EXPECT_EQ(lrep.sessions(0).id(), "sout-life");
        grpc::ClientContext sctx;
        framedag::IdRequest sid;
        sid.set_id("sout-life");
        framedag::SimpleReply srep;
        ASSERT_TRUE(stub->StopStreamingOut(&sctx, sid, &srep).ok());
        EXPECT_EQ(srep.message(), "ok");
        grpc::ClientContext sctx2;
        framedag::SimpleReply srep2;
        EXPECT_EQ(stub->StopStreamingOut(&sctx2, sid, &srep2).error_code(),
                  grpc::StatusCode::NOT_FOUND);
        std::remove("/tmp/framedag_stream_life.flv");
    }

    // Streaming-in validation, invalid URL start failure and missing stop.
    {
        grpc::ClientContext ctx;
        framedag::streaming_agent::StreamingInAgentRequest req;
        framedag::streaming_agent::StreamingSessionInfo rep;
        EXPECT_EQ(stub->StartStreamingIn(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::INVALID_ARGUMENT);
    }
    {
        grpc::ClientContext ctx;
        framedag::streaming_agent::StreamingInAgentRequest req;
        req.set_id("sin-bad-url");
        req.set_url("/tmp/does-not-exist-framedag-input.flv");
        req.set_enableaudio(true);
        req.set_enablevideo(true);
        framedag::streaming_agent::StreamingSessionInfo rep;
        auto st = stub->StartStreamingIn(&ctx, req, &rep);
        EXPECT_EQ(st.error_code(), grpc::StatusCode::INTERNAL);
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-sin");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->StopStreamingIn(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }

    svc.shutdown();
    server->Shutdown();
}

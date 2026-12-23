// Copyright (C) <2026> OWT C++20 Refactor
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

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <gtest/gtest.h>
#include <grpcpp/grpcpp.h>

extern "C" {
#include <libavformat/avformat.h>
}

#include <AudioAgentService.h>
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
using namespace owt_base;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;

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

http::response<http::string_body> sendHttp(uint16_t port,
                                           http::verb method,
                                           const std::string& target,
                                           const std::string& contentType,
                                           const std::string& body)
{
    boost::asio::io_context ioc;
    tcp::resolver resolver(ioc);
    beast::tcp_stream stream(ioc);
    stream.connect(resolver.resolve("127.0.0.1", std::to_string(port)));

    http::request<http::string_body> req{method, target, 11};
    req.set(http::field::host, "127.0.0.1");
    if (!contentType.empty()) {
        req.set(http::field::content_type, contentType);
    }
    req.body() = body;
    req.prepare_payload();
    http::write(stream, req);

    beast::flat_buffer buffer;
    http::response<http::string_body> res;
    http::read(stream, buffer, res);
    beast::error_code ec;
    stream.socket().shutdown(tcp::socket::shutdown_both, ec);
    return res;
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

    owt_streaming::StreamingAgentService streamSvc;
    std::unique_ptr<grpc::Server> streamServer;
    const std::string streamAddr = startGrpcServer(&streamSvc, streamServer);
    auto stub = owt::streaming_agent::StreamingAgent::NewStub(
        grpc::CreateChannel(streamAddr, grpc::InsecureChannelCredentials()));

    const std::string flvPath = "/tmp/owt_ext_stream.flv";
    const std::string hlsDir = "/tmp/owt_ext_hls";
    const std::string hlsPath = hlsDir + "/live.m3u8";
    std::remove(flvPath.c_str());
    std::error_code ec;
    std::filesystem::remove_all(hlsDir, ec);
    std::filesystem::create_directories(hlsDir, ec);

    // 1. Start FLV + HLS egress sessions
    {
        grpc::ClientContext ctx1, ctx2;
        owt::streaming_agent::StreamingOutRequest r1, r2;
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

        owt::streaming_agent::StreamingSessionInfo rep1, rep2;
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
        owt::IdRequest id1, id2;
        id1.set_id("out_flv");
        id2.set_id("out_hls");
        owt::SimpleReply sr;
        ASSERT_TRUE(stub->StopStreamingOut(&c1, id1, &sr).ok());
        ASSERT_TRUE(stub->StopStreamingOut(&c2, id2, &sr).ok());
    }

    EXPECT_TRUE(std::filesystem::exists(flvPath));
    EXPECT_GT(std::filesystem::file_size(flvPath), 0u);
    EXPECT_TRUE(std::filesystem::exists(hlsPath));

    // 2. StreamingIn demux from the generated FLV file -> InternalServer -> InternalClient
    {
        grpc::ClientContext ctx;
        owt::streaming_agent::StreamingInAgentRequest req;
        req.set_id("in_flv_1");
        req.set_url(flvPath);
        req.set_enableaudio(false);
        req.set_enablevideo(true);
        owt::streaming_agent::StreamingSessionInfo rep;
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
        owt::IdRequest sreq;
        sreq.set_id("in_flv_1");
        owt::SimpleReply srep;
        ASSERT_TRUE(stub->StopStreamingIn(&sctx, sreq, &srep).ok());
    }

    std::remove(flvPath.c_str());
    std::filesystem::remove_all(hlsDir, ec);
    streamSvc.shutdown();
    streamServer->Shutdown();
}

TEST(StreamingAndWhipWhepTest, WhipAndWhepHttpSignalingLifecycle)
{
    owt_cluster::ClusterManagerConfig cmCfg;
    cmCfg.checkAlivePeriodMs = 1000;
    cmCfg.checkAliveCount = 3;
    owt_cluster::ClusterManagerService cmSvc(cmCfg);
    std::unique_ptr<grpc::Server> cmServer;
    const std::string cmAddr = startGrpcServer(&cmSvc, cmServer);

    owt_webrtc::WebRtcAgentConfig rtcCfg;
    rtcCfg.internalIp = "127.0.0.1";
    owt_webrtc::WebRtcAgentService rtcSvc(rtcCfg);
    std::unique_ptr<grpc::Server> rtcServer;
    const std::string rtcAddr = startGrpcServer(&rtcSvc, rtcServer);

    owt_conference::ConferenceAgentConfig confCfg;
    confCfg.clusterManagerAddress = cmAddr;
    confCfg.webrtcAgentAddress = rtcAddr;
    confCfg.defaultMixViews.clear();
    owt_conference::ConferenceAgentService confSvc(confCfg);
    std::unique_ptr<grpc::Server> confServer;
    const std::string confAddr = startGrpcServer(&confSvc, confServer);

    const auto confPortOffset = confAddr.rfind(':');
    ASSERT_NE(confPortOffset, std::string::npos);
    const auto confPortOpt = owt_common::parseNumber<uint16_t>(
        std::string_view(confAddr).substr(confPortOffset + 1));
    ASSERT_TRUE(confPortOpt.has_value());
    const uint16_t confPort = *confPortOpt;
    {
        auto cmStub = owt::cluster_manager::ClusterManager::NewStub(
            grpc::CreateChannel(cmAddr, grpc::InsecureChannelCredentials()));
        grpc::ClientContext ctx;
        owt::cluster_manager::JoinInfo j;
        j.set_id("conf-whip-1");
        j.set_purpose("conference");
        j.mutable_info()->set_ip("127.0.0.1");
        j.mutable_info()->set_grpcport(confPort);
        j.mutable_info()->set_maxload(1.0);
        j.mutable_info()->set_state(2);
        owt::cluster_manager::JoinReply jr;
        ASSERT_TRUE(cmStub->Join(&ctx, j, &jr).ok());
    }

    owt_portal::PortalConfig pCfg;
    pCfg.wsIp = "127.0.0.1";
    pCfg.wsPort = 0;
    pCfg.clusterManagerAddress = cmAddr;
    pCfg.conferenceAddress = confAddr;
    owt_portal::PortalServer portal(pCfg);
    ASSERT_TRUE(portal.start());
    const uint16_t port = portal.listeningPort();

    // OPTIONS CORS preflight
    auto optRes = sendHttp(port, http::verb::options, "/whip/room-whip", "", "");
    EXPECT_EQ(optRes.result(), http::status::no_content);
    EXPECT_EQ(optRes[http::field::access_control_allow_origin], "*");

    // POST /whip/room-whip
    auto whipRes = sendHttp(port, http::verb::post, "/whip/room-whip",
                            "application/sdp", makeOfferSdp("sendonly"));
    ASSERT_EQ(whipRes.result(), http::status::created) << whipRes.body();
    EXPECT_EQ(whipRes[http::field::content_type], "application/sdp");
    const std::string whipLoc(whipRes[http::field::location]);
    EXPECT_TRUE(whipLoc.starts_with("/whip/resource/"));
    EXPECT_NE(whipRes.body().find("v=0"), std::string::npos);

    // PATCH Trickle ICE
    auto patchRes = sendHttp(port, http::verb::patch, whipLoc,
                             "application/trickle-ice-sdpfrag",
                             "a=mid:0\r\na=end-of-candidates\r\n");
    EXPECT_EQ(patchRes.result(), http::status::no_content);

    // POST /whep/room-whip
    auto whepRes = sendHttp(port, http::verb::post, "/whep/room-whip",
                            "application/sdp", makeOfferSdp("recvonly"));
    ASSERT_EQ(whepRes.result(), http::status::created) << whepRes.body();
    const std::string whepLoc(whepRes[http::field::location]);
    EXPECT_TRUE(whepLoc.starts_with("/whep/resource/"));
    EXPECT_NE(whepRes.body().find("v=0"), std::string::npos);

    // DELETE both resources
    auto delWhep = sendHttp(port, http::verb::delete_, whepLoc, "", "");
    EXPECT_EQ(delWhep.result(), http::status::ok);
    auto delWhip = sendHttp(port, http::verb::delete_, whipLoc, "", "");
    EXPECT_EQ(delWhip.result(), http::status::ok);

    portal.stop();
    confSvc.shutdown();
    confServer->Shutdown();
    rtcSvc.shutdown();
    rtcServer->Shutdown();
    cmSvc.shutdown();
    cmServer->Shutdown();
}

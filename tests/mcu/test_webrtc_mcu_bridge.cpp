// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <numbers>
#include <span>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include <FFmpegFrameEncoder.h>
#include <I420Buffer.h>
#include <InternalClient.h>
#include <InternalServer.h>

#include "AudioAgentService.h"
#include "AudioCodec.h"
#include "VideoAgentService.h"
#include "WebRtcAgentService.h"

using namespace std::chrono_literals;

namespace {

std::vector<uint8_t> makeOpusPacket(framedag_audio::AudioEncoder& enc)
{
    std::vector<int16_t> pcm(static_cast<size_t>(framedag_audio::kMixInterleavedSamples));
    for (int i = 0; i < framedag_audio::kMixSamplesPerChannel; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(framedag_audio::kMixSampleRate);
        const auto s = static_cast<int16_t>(9000.0 * std::sin(2.0 * std::numbers::pi * 523.25 * t));
        pcm[static_cast<size_t>(i) * 2] = s;
        pcm[static_cast<size_t>(i) * 2 + 1] = s;
    }
    std::vector<uint8_t> out;
    enc.encode(pcm.data(), framedag_audio::kMixSamplesPerChannel, out);
    return out;
}

std::vector<uint8_t> makeVp8Keyframe(int w, int h, uint8_t yVal)
{
    auto buf = framedag_base::I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        std::memset(buf->MutableDataY() + y * buf->StrideY(), yVal, static_cast<size_t>(w));
    }
    for (int y = 0; y < buf->ChromaHeight(); ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), 128, static_cast<size_t>(buf->ChromaWidth()));
        std::memset(buf->MutableDataV() + y * buf->StrideV(), 128, static_cast<size_t>(buf->ChromaWidth()));
    }
    class Cap final : public framedag_base::FrameDestination {
    public:
        std::vector<uint8_t> data;
        void onFrame(const framedag_base::Frame& f) override
        {
            if (f.format == framedag_base::FRAME_FORMAT_VP8 && f.payload && f.length > 0) {
                data.assign(f.payload, f.payload + f.length);
            }
        }
    } cap;
    framedag_base::FFmpegFrameEncoder enc(framedag_base::FRAME_FORMAT_VP8);
    int32_t sid = enc.generateStream(static_cast<uint32_t>(w), static_cast<uint32_t>(h), 15, 400, 1, &cap);
    if (sid < 0) {
        return {};
    }
    framedag_base::RawVideoFrame raw{buf, 0};
    framedag_base::Frame f{};
    f.format = framedag_base::FRAME_FORMAT_I420;
    f.payload = reinterpret_cast<uint8_t*>(&raw);
    enc.onFrame(f);
    enc.degenerateStream(sid);
    return cap.data;
}

class MediaSource final : public framedag_base::FrameSource {
public:
    void pushAudio(std::span<const uint8_t> pkt, uint32_t ts)
    {
        framedag_base::Frame f{};
        f.format = framedag_base::FRAME_FORMAT_OPUS;
        f.payload = const_cast<uint8_t*>(pkt.data());
        f.length = static_cast<uint32_t>(pkt.size());
        f.timeStamp = ts;
        deliverFrame(f);
    }
    void pushVideo(std::span<const uint8_t> pkt, uint32_t ts, uint16_t w, uint16_t h)
    {
        framedag_base::Frame f{};
        f.format = framedag_base::FRAME_FORMAT_VP8;
        f.payload = const_cast<uint8_t*>(pkt.data());
        f.length = static_cast<uint32_t>(pkt.size());
        f.timeStamp = ts;
        f.additionalInfo.video.width = w;
        f.additionalInfo.video.height = h;
        f.additionalInfo.video.isKeyFrame = true;
        deliverFrame(f);
    }
};

class NoopServerListener final : public framedag_base::InternalServer::Listener {
public:
    void onConnected(const std::string& /*id*/) override {}
    void onDisconnected(const std::string& /*id*/) override {}
};

class NoopClientListener final : public framedag_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

} // namespace

TEST(WebRtcMcuBridgeTest, CrossAgentInternalTcpForwarding)
{
    // Start AudioAgent, VideoAgent, and WebRtcAgent on ephemeral ports.
    framedag_audio::AudioAgentConfig audioCfg;
    audioCfg.internalIp = "127.0.0.1";
    framedag_audio::AudioAgentService audioSvc(audioCfg);
    int audioPort = 0;
    grpc::ServerBuilder ab;
    ab.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &audioPort);
    ab.RegisterService(&audioSvc);
    auto audioServer = ab.BuildAndStart();
    ASSERT_NE(audioServer, nullptr);

    framedag_video::VideoAgentConfig videoCfg;
    videoCfg.internalIp = "127.0.0.1";
    videoCfg.defaultWidth = 320;
    videoCfg.defaultHeight = 160;
    videoCfg.defaultFramerate = 15;
    framedag_video::VideoAgentService videoSvc(videoCfg);
    int videoPort = 0;
    grpc::ServerBuilder vb;
    vb.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &videoPort);
    vb.RegisterService(&videoSvc);
    auto videoServer = vb.BuildAndStart();
    ASSERT_NE(videoServer, nullptr);

    framedag_webrtc::WebRtcAgentConfig rtcCfg;
    rtcCfg.internalIp = "127.0.0.1";
    rtcCfg.includeLoopback = true;
    framedag_webrtc::WebRtcAgentService rtcSvc(rtcCfg);
    int rtcPort = 0;
    grpc::ServerBuilder rb;
    rb.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &rtcPort);
    rb.RegisterService(&rtcSvc);
    auto rtcServer = rb.BuildAndStart();
    ASSERT_NE(rtcServer, nullptr);

    auto audioStub = framedag::audio_agent::AudioAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(audioPort), grpc::InsecureChannelCredentials()));
    auto videoStub = framedag::video_agent::VideoAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(videoPort), grpc::InsecureChannelCredentials()));
    auto rtcStub = framedag::webrtc_agent::WebRTCAgent::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(rtcPort), grpc::InsecureChannelCredentials()));

    // Query internal TCP addresses
    framedag::AddressReply audioAddr, videoAddr;
    {
        grpc::ClientContext c1, c2;
        ASSERT_TRUE(audioStub->GetInternalAddress(&c1, framedag::Empty{}, &audioAddr).ok());
        ASSERT_TRUE(videoStub->GetInternalAddress(&c2, framedag::Empty{}, &videoAddr).ok());
        ASSERT_GT(audioAddr.port(), 0);
        ASSERT_GT(videoAddr.port(), 0);
    }

    // Init Audio & Video mixers
    {
        grpc::ClientContext c1, c2;
        framedag::InitRequest aReq, vReq;
        aReq.set_id("amix");
        aReq.set_type("mixing");
        vReq.set_id("vmix");
        vReq.set_type("mixing");
        framedag::audio_agent::InitReply aRep;
        framedag::video_agent::InitReply vRep;
        ASSERT_TRUE(audioStub->Init(&c1, aReq, &aRep).ok());
        ASSERT_TRUE(videoStub->Init(&c2, vReq, &vRep).ok());
    }

    // Upstream source pushing Opus + VP8
    NoopServerListener srvListener;
    framedag_base::InternalServer upstream("tcp", 0, 0, &srvListener);
    MediaSource mediaSrc;
    upstream.addSource("up-audio", &mediaSrc);
    upstream.addSource("up-video", &mediaSrc);

    // Register inputs & Linkup to upstream
    {
        grpc::ClientContext c1, c2;
        framedag::AddInputRequest aIn, vIn;
        aIn.set_id("ain1");
        aIn.set_type("internal");
        aIn.mutable_media()->mutable_audio()->set_codec("opus_48000_2");
        vIn.set_id("vin1");
        vIn.set_type("internal");
        vIn.mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply r1, r2;
        ASSERT_TRUE(audioStub->AddInput(&c1, aIn, &r1).ok());
        ASSERT_TRUE(videoStub->AddInput(&c2, vIn, &r2).ok());
    }
    {
        grpc::ClientContext c1, c2;
        framedag::LinkupRequest aLink, vLink;
        aLink.set_id("ain1");
        aLink.mutable_from()->mutable_audio()->set_id("up-audio");
        aLink.mutable_from()->mutable_audio()->set_ip("127.0.0.1");
        aLink.mutable_from()->mutable_audio()->set_port(static_cast<int32_t>(upstream.getListeningPort()));
        vLink.set_id("vin1");
        vLink.mutable_from()->mutable_video()->set_id("up-video");
        vLink.mutable_from()->mutable_video()->set_ip("127.0.0.1");
        vLink.mutable_from()->mutable_video()->set_port(static_cast<int32_t>(upstream.getListeningPort()));
        framedag::SimpleReply r1, r2;
        ASSERT_TRUE(audioStub->Linkup(&c1, aLink, &r1).ok());
        ASSERT_TRUE(videoStub->Linkup(&c2, vLink, &r2).ok());
    }

    // Generate mixed Opus and VP8 outputs
    std::string aOutId, vOutId;
    {
        grpc::ClientContext c1, c2;
        framedag::GenerateRequest aGen, vGen;
        aGen.mutable_media()->mutable_audio()->mutable_format()->set_codec("opus_48000_2");
        auto* vopt = vGen.mutable_media()->mutable_video();
        vopt->mutable_format()->set_codec("vp8");
        vopt->mutable_parameters()->mutable_resolution()->set_width(320);
        vopt->mutable_parameters()->mutable_resolution()->set_height(160);
        vopt->mutable_parameters()->set_framerate(15);
        vopt->mutable_parameters()->set_keyframeinterval(1);
        framedag::GenerateReply aRep, vRep;
        ASSERT_TRUE(audioStub->Generate(&c1, aGen, &aRep).ok());
        ASSERT_TRUE(videoStub->Generate(&c2, vGen, &vRep).ok());
        aOutId = aRep.id();
        vOutId = vRep.id();
    }

    // Also verify WebRtcAgentService can CreateTransport + Subscribe + Linkup pulling from both MCU agents.
    {
        grpc::ClientContext c;
        framedag::webrtc_agent::TransportRequest trReq;
        trReq.set_id("rtc-t1");
        framedag::SimpleReply rep;
        ASSERT_TRUE(rtcStub->CreateTransport(&c, trReq, &rep).ok());
    }
    {
        grpc::ClientContext c;
        framedag::SubscribeRequest subReq;
        subReq.set_id("rtc-sub1");
        subReq.set_type("webrtc");
        framedag::webrtc_agent::RequestOption opt;
        opt.set_transportid("rtc-t1");
        auto* trk = opt.add_tracks();
        trk->set_mid("0");
        trk->set_type("video");
        subReq.mutable_option()->PackFrom(opt);
        framedag::SubscribeReply rep;
        ASSERT_TRUE(rtcStub->Subscribe(&c, subReq, &rep).ok());
    }
    {
        grpc::ClientContext c;
        framedag::LinkupRequest linkReq;
        linkReq.set_id("rtc-sub1");
        auto* v = linkReq.mutable_from()->mutable_video();
        v->set_id(vOutId);
        v->set_ip("127.0.0.1");
        v->set_port(videoAddr.port());
        auto* a = linkReq.mutable_from()->mutable_audio();
        a->set_id(aOutId);
        a->set_ip("127.0.0.1");
        a->set_port(audioAddr.port());
        framedag::SimpleReply rep;
        ASSERT_TRUE(rtcStub->Linkup(&c, linkReq, &rep).ok());
    }

    // Independently verify real mixed Opus & VP8 packets arrive over InternalClient from both agents.
    std::mutex rxMutex;
    std::condition_variable rxCv;
    std::atomic<int> audioPkts{0};
    std::atomic<int> videoPkts{0};

    class CountSink final : public framedag_base::FrameDestination {
    public:
        CountSink(std::atomic<int>& counter, std::condition_variable& cv)
            : m_counter(counter), m_cv(cv) {}
        void onFrame(const framedag_base::Frame& f) override
        {
            if (f.payload && f.length > 0) {
                m_counter.fetch_add(1, std::memory_order_release);
                m_cv.notify_all();
            }
        }
    private:
        std::atomic<int>& m_counter;
        std::condition_variable& m_cv;
    } aSink(audioPkts, rxCv), vSink(videoPkts, rxCv);

    NoopClientListener cliListener;
    framedag_base::InternalClient aClient(
        aOutId, "tcp", "127.0.0.1", static_cast<unsigned int>(audioAddr.port()), &cliListener);
    framedag_base::InternalClient vClient(
        vOutId, "tcp", "127.0.0.1", static_cast<unsigned int>(videoAddr.port()), &cliListener);
    aClient.addAudioDestination(&aSink);
    vClient.addVideoDestination(&vSink);

    std::this_thread::sleep_for(80ms);

    framedag_audio::AudioEncoder opusEnc;
    ASSERT_TRUE(opusEnc.init(framedag_base::FRAME_FORMAT_OPUS));
    auto vp8Kf = makeVp8Keyframe(160, 160, 180);
    ASSERT_FALSE(vp8Kf.empty());
    mediaSrc.pushVideo(vp8Kf, 0, 160, 160);
    for (int i = 0; i < 6; ++i) {
        auto opus = makeOpusPacket(opusEnc);
        mediaSrc.pushAudio(opus, static_cast<uint32_t>(i * 960));
        std::this_thread::sleep_for(20ms);
    }

    {
        std::unique_lock<std::mutex> lock(rxMutex);
        ASSERT_TRUE(rxCv.wait_for(lock, 5s, [&] {
            return audioPkts.load(std::memory_order_acquire) >= 1 &&
                   videoPkts.load(std::memory_order_acquire) >= 1;
        })) << "audioPkts=" << audioPkts.load() << " videoPkts=" << videoPkts.load();
    }

    aClient.removeAudioDestination(&aSink);
    vClient.removeVideoDestination(&vSink);

    // Graceful cross-agent shutdown
    rtcSvc.shutdown();
    rtcServer->Shutdown();
    videoSvc.shutdown();
    videoServer->Shutdown();
    audioSvc.shutdown();
    audioServer->Shutdown();
}

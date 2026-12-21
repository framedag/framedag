// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <grpcpp/grpcpp.h>
#include <nlohmann/json.hpp>

#include <AnalyticsAgentService.h>
#include <AudioCodec.h>
#include <FFmpegFrameEncoder.h>
#include <I420Buffer.h>
#include <internal/InternalServer.h>

using namespace owt_base;
using json = nlohmann::json;

namespace {

class DummyServerListener final : public InternalServer::Listener {
public:
    void onConnected(const std::string&) override {}
    void onDisconnected(const std::string&) override {}
};

class RelaySource final : public FrameSource, public FrameDestination {
public:
    void onFrame(const Frame& f) override { deliverFrame(f); }
};

class CustomCounterAnalyzer final : public owt_analytics::IVideoAnalyzer {
public:
    std::string name() const override { return "custom-test"; }
    std::optional<owt_analytics::AnalysisResult> analyze(const I420Buffer& frame,
                                                         uint32_t) override
    {
        owt_analytics::AnalysisResult r;
        r.kind = "custom_event";
        r.timestampMs = 12345;
        r.payloadJson = json{{"w", frame.width()}, {"h", frame.height()}}.dump();
        return r;
    }
};

std::shared_ptr<I420Buffer> makeSolidFrame(int w, int h, uint8_t yVal)
{
    auto buf = I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        std::memset(buf->MutableDataY() + y * buf->StrideY(), yVal, static_cast<size_t>(w));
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

} // namespace

TEST(AnalyticsAgentTest, MotionAudioEnergyAndCustomPluginEvents)
{
    DummyServerListener srvListener;
    InternalServer mediaServer("tcp", 0, 0, &srvListener);
    RelaySource mediaSrc;
    mediaServer.addSource("ana_stream", &mediaSrc);

    owt_analytics::AnalyticsPluginRegistry::instance().registerVideoAnalyzer(
        "custom-test", [] { return std::make_unique<CustomCounterAnalyzer>(); });

    owt_analytics::AnalyticsAgentService svc;
    std::unique_ptr<grpc::Server> server;
    const std::string addr = startGrpcServer(&svc, server);
    auto stub = owt::analytics_agent::AnalyticsAgent::NewStub(
        grpc::CreateChannel(addr, grpc::InsecureChannelCredentials()));

    std::mutex evMutex;
    std::vector<owt::analytics_agent::AnalyticsEvent> events;
    grpc::ClientContext evCtx;
    std::thread evThread([&] {
        owt::IdRequest req;
        req.set_id("*");
        auto reader = stub->ListenToEvents(&evCtx, req);
        owt::analytics_agent::AnalyticsEvent ev;
        while (reader->Read(&ev)) {
            std::lock_guard<std::mutex> lock(evMutex);
            events.push_back(std::move(ev));
        }
        (void)reader->Finish();
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Start built-in motion + audio-energy session
    {
        grpc::ClientContext ctx;
        owt::analytics_agent::StartAnalysisRequest req;
        req.set_id("ana_1");
        req.set_algorithm("both");
        req.mutable_audiosource()->set_id("ana_stream");
        req.mutable_audiosource()->set_ip("127.0.0.1");
        req.mutable_audiosource()->set_port(static_cast<int32_t>(mediaServer.getListeningPort()));
        req.mutable_videosource()->set_id("ana_stream");
        req.mutable_videosource()->set_ip("127.0.0.1");
        req.mutable_videosource()->set_port(static_cast<int32_t>(mediaServer.getListeningPort()));
        owt::analytics_agent::AnalysisSessionInfo rep;
        ASSERT_TRUE(stub->StartAnalysis(&ctx, req, &rep).ok());
    }
    // Start custom plugin session
    {
        grpc::ClientContext ctx;
        owt::analytics_agent::StartAnalysisRequest req;
        req.set_id("ana_custom");
        req.set_algorithm("custom-test");
        req.mutable_videosource()->set_id("ana_stream");
        req.mutable_videosource()->set_ip("127.0.0.1");
        req.mutable_videosource()->set_port(static_cast<int32_t>(mediaServer.getListeningPort()));
        owt::analytics_agent::AnalysisSessionInfo rep;
        ASSERT_TRUE(stub->StartAnalysis(&ctx, req, &rep).ok());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    // Send VP8 video frames with big luminance jump (guarantees motionDetected=true)
    FFmpegFrameEncoder enc(FRAME_FORMAT_VP8);
    const int32_t sid = enc.generateStream(160, 120, 15, 250, 1, &mediaSrc);
    ASSERT_GT(sid, 0);
    for (int i = 0; i < 4; ++i) {
        auto buf = makeSolidFrame(160, 120, (i % 2 == 0) ? 20 : 220);
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000 + 90000)};
        Frame vf{};
        vf.format = FRAME_FORMAT_I420;
        vf.payload = reinterpret_cast<uint8_t*>(&raw);
        vf.timeStamp = raw.timestamp;
        vf.additionalInfo.video.width = 160;
        vf.additionalInfo.video.height = 120;
        enc.onFrame(vf);
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    enc.degenerateStream(sid);

    // Send real Opus sine-wave audio frames
    owt_audio::AudioEncoder opusEnc;
    ASSERT_TRUE(opusEnc.init(FRAME_FORMAT_OPUS));
    std::vector<int16_t> pcm(owt_audio::kMixInterleavedSamples);
    for (int i = 0; i < owt_audio::kMixSamplesPerChannel; ++i) {
        const int16_t s = static_cast<int16_t>(10000.0 * std::sin(2.0 * 3.14159265 * 440.0 * i / 48000.0));
        pcm[i * 2] = s;
        pcm[i * 2 + 1] = s;
    }
    std::vector<uint8_t> opusOut;
    ASSERT_TRUE(opusEnc.encode(pcm.data(), owt_audio::kMixSamplesPerChannel, opusOut));
    for (int i = 0; i < 3; ++i) {
        Frame af{};
        af.format = FRAME_FORMAT_OPUS;
        af.payload = opusOut.data();
        af.length = static_cast<uint32_t>(opusOut.size());
        af.timeStamp = static_cast<uint32_t>(i * 960);
        af.additionalInfo.audio.sampleRate = 48000;
        af.additionalInfo.audio.channels = 2;
        mediaSrc.onFrame(af);
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    bool sawMotion = false, sawEnergy = false, sawCustom = false;
    for (int retry = 0; retry < 40 && !(sawMotion && sawEnergy && sawCustom); ++retry) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        std::lock_guard<std::mutex> lock(evMutex);
        for (const auto& ev : events) {
            if (ev.kind() == "video_motion") {
                auto j = json::parse(ev.payloadjson(), nullptr, false);
                if (!j.is_discarded() && j.value("motionDetected", false)) {
                    sawMotion = true;
                }
            } else if (ev.kind() == "audio_energy") {
                auto j = json::parse(ev.payloadjson(), nullptr, false);
                if (!j.is_discarded() && j.value("speechActive", false)) {
                    sawEnergy = true;
                }
            } else if (ev.kind() == "custom_event") {
                sawCustom = true;
            }
        }
    }

    EXPECT_TRUE(sawMotion);
    EXPECT_TRUE(sawEnergy);
    EXPECT_TRUE(sawCustom);

    evCtx.TryCancel();
    evThread.join();
    svc.shutdown();
    server->Shutdown();
}

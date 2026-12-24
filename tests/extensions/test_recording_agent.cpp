// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>
#include <grpcpp/grpcpp.h>
#include <nlohmann/json.hpp>

extern "C" {
#include <libavformat/avformat.h>
}

#include <MediaHubService.h>
#include <FFmpegFrameEncoder.h>
#include <I420Buffer.h>
#include <RecordingAgentService.h>
#include <internal/InternalServer.h>

using namespace std::chrono_literals;

using namespace framedag_base;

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

struct FormatCtxDeleter {
    void operator()(AVFormatContext* c) const
    {
        if (c) {
            avformat_close_input(&c);
        }
    }
};

struct PacketDeleter {
    void operator()(AVPacket* p) const
    {
        av_packet_free(&p);
    }
};

bool verifyMediaFile(const std::string& path, AVCodecID expectedVideo, AVCodecID expectedAudio)
{
    AVFormatContext* rawCtx = nullptr;
    if (avformat_open_input(&rawCtx, path.c_str(), nullptr, nullptr) < 0) {
        return false;
    }
    std::unique_ptr<AVFormatContext, FormatCtxDeleter> ctx(rawCtx);
    if (avformat_find_stream_info(ctx.get(), nullptr) < 0) {
        return false;
    }
    bool foundV = (expectedVideo == AV_CODEC_ID_NONE);
    bool foundA = (expectedAudio == AV_CODEC_ID_NONE);
    for (unsigned i = 0; i < ctx->nb_streams; ++i) {
        const auto id = ctx->streams[i]->codecpar->codec_id;
        if (id == expectedVideo) foundV = true;
        if (id == expectedAudio) foundA = true;
    }
    std::unique_ptr<AVPacket, PacketDeleter> pkt(av_packet_alloc());
    if (!pkt) {
        return false;
    }
    int count = 0;
    while (av_read_frame(ctx.get(), pkt.get()) >= 0) {
        ++count;
        av_packet_unref(pkt.get());
    }
    return foundV && foundA && count > 0;
}

} // namespace

TEST(RecordingAgentTest, RecordsMkvAndMp4ViaGrpcAndMediaHubOrchestration)
{
    DummyServerListener srvListener;
    InternalServer mediaServer("tcp", 0, 0, &srvListener);
    ASSERT_GT(mediaServer.getListeningPort(), 0u);

    RelaySource vp8Src;
    RelaySource h264Src;
    mediaServer.addSource("stream_vp8", &vp8Src);
    mediaServer.addSource("stream_h264", &h264Src);

    framedag_recording::RecordingAgentConfig recCfg;
    recCfg.defaultOutputDir = "/tmp/framedag_test_rec_dir";
    framedag_recording::RecordingAgentService recSvc(recCfg);
    std::unique_ptr<grpc::Server> recServer;
    const std::string recAddr = startGrpcServer(&recSvc, recServer);
    auto recStub = framedag::recording_agent::RecordingAgent::NewStub(
        grpc::CreateChannel(recAddr, grpc::InsecureChannelCredentials()));

    // 1. Direct gRPC recording: VP8 + Opus -> MKV
    const std::string mkvPath = "/tmp/framedag_ext_rec_test.mkv";
    std::remove(mkvPath.c_str());
    {
        grpc::ClientContext ctx;
        framedag::recording_agent::StartRecordingRequest req;
        req.set_id("rec_mkv_1");
        req.set_container("mkv");
        req.set_outputpath(mkvPath);
        req.mutable_audiosource()->set_id("stream_vp8");
        req.mutable_audiosource()->set_ip("127.0.0.1");
        req.mutable_audiosource()->set_port(static_cast<int32_t>(mediaServer.getListeningPort()));
        req.mutable_videosource()->set_id("stream_vp8");
        req.mutable_videosource()->set_ip("127.0.0.1");
        req.mutable_videosource()->set_port(static_cast<int32_t>(mediaServer.getListeningPort()));
        framedag::recording_agent::RecordingInfo rep;
        ASSERT_TRUE(recStub->StartRecording(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.status(), "recording");

        std::this_thread::sleep_for(150ms);

        FFmpegFrameEncoder enc(FRAME_FORMAT_VP8);
        const int32_t sid = enc.generateStream(160, 120, 15, 250, 1, &vp8Src);
        ASSERT_GT(sid, 0);
        const std::array<uint8_t, 3> opusDummy{0xF8, 0xFF, 0xFE};
        for (int i = 0; i < 6; ++i) {
            auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 17));
            RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000 + 90000)};
            Frame vf{};
            vf.format = FRAME_FORMAT_I420;
            vf.payload = reinterpret_cast<uint8_t*>(&raw);
            vf.timeStamp = raw.timestamp;
            vf.additionalInfo.video.width = 160;
            vf.additionalInfo.video.height = 120;
            enc.onFrame(vf);

            Frame af{};
            af.format = FRAME_FORMAT_OPUS;
            af.payload = const_cast<uint8_t*>(opusDummy.data());
            af.length = static_cast<uint32_t>(opusDummy.size());
            af.timeStamp = static_cast<uint32_t>(i * 960);
            af.additionalInfo.audio.sampleRate = 48000;
            af.additionalInfo.audio.channels = 2;
            vp8Src.onFrame(af);
            std::this_thread::sleep_for(15ms);
        }
        enc.degenerateStream(sid);
        std::this_thread::sleep_for(150ms);

        grpc::ClientContext sctx;
        framedag::IdRequest sreq;
        sreq.set_id("rec_mkv_1");
        framedag::recording_agent::RecordingInfo srep;
        ASSERT_TRUE(recStub->StopRecording(&sctx, sreq, &srep).ok());
        EXPECT_EQ(srep.status(), "stopped");
        EXPECT_GT(srep.videoframes(), 0u);
        EXPECT_GT(srep.audioframes(), 0u);
    }
    EXPECT_TRUE(verifyMediaFile(mkvPath, AV_CODEC_ID_VP8, AV_CODEC_ID_OPUS));
    std::remove(mkvPath.c_str());

    // 2. Orchestrated via MediaHub::AddServerSideMediaSubscription("recording") -> fMP4 (H.264)
    framedag_media_hub::MediaHubConfig confCfg;
    confCfg.recordingAgentAddress = recAddr;
    confCfg.defaultMixViews.clear();
    framedag_media_hub::MediaHubService confSvc(confCfg);
    confSvc.registerExternalMediaStreamForCascade(
        "stream_h264", "127.0.0.1", static_cast<int32_t>(mediaServer.getListeningPort()), false, true);
    std::unique_ptr<grpc::Server> confServer;
    const std::string confAddr = startGrpcServer(&confSvc, confServer);
    auto confStub = framedag::media_hub::MediaHub::NewStub(
        grpc::CreateChannel(confAddr, grpc::InsecureChannelCredentials()));

    const std::string mp4Path = "/tmp/framedag_ext_rec_conf.mp4";
    std::remove(mp4Path.c_str());
    {
        grpc::ClientContext ctx;
        framedag::media_hub::ServerMediaSubscriptionRequest req;
        req.set_sessionid("session-rec");
        auto* info = req.mutable_subinfo();
        info->set_type("recording");
        info->mutable_media()->mutable_video()->set_from("stream_h264");
        info->mutable_connection()->set_container("mp4");
        info->mutable_connection()->set_url(mp4Path);
        framedag::media_hub::MediaSubscription sub;
        ASSERT_TRUE(confStub->AddServerSideMediaSubscription(&ctx, req, &sub).ok());
        ASSERT_FALSE(sub.id().empty());
        EXPECT_EQ(sub.storage(), mp4Path);

        std::this_thread::sleep_for(150ms);

        FFmpegFrameEncoder enc(FRAME_FORMAT_H264);
        const int32_t sid = enc.generateStream(160, 120, 15, 300, 1, &h264Src);
        ASSERT_GT(sid, 0);
        for (int i = 0; i < 6; ++i) {
            auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 23));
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

        grpc::ClientContext dctx;
        framedag::media_hub::TypeRequest dreq;
        dreq.set_type("recording");
        dreq.set_id(sub.id());
        framedag::SimpleReply drep;
        ASSERT_TRUE(confStub->DeleteMediaSubscription(&dctx, dreq, &drep).ok());
    }
    EXPECT_TRUE(verifyMediaFile(mp4Path, AV_CODEC_ID_H264, AV_CODEC_ID_NONE));
    std::remove(mp4Path.c_str());

    confSvc.shutdown();
    confServer->Shutdown();
    recSvc.shutdown();
    recServer->Shutdown();
}

TEST(RecordingAgentTest, RecordsSegmentedHlsWithMetadata)
{
    DummyServerListener srvListener;
    InternalServer mediaServer("tcp", 0, 0, &srvListener);
    ASSERT_GT(mediaServer.getListeningPort(), 0u);

    RelaySource h264Src;
    mediaServer.addSource("stream_hls", &h264Src);

    const auto outDir =
        std::filesystem::temp_directory_path() / "framedag_hls_rec_test";
    std::error_code ec;
    std::filesystem::remove_all(outDir, ec);

    framedag_recording::RecordingAgentConfig recCfg;
    recCfg.defaultOutputDir = (outDir / "default").string();
    framedag_recording::RecordingAgentService recSvc(recCfg);
    std::unique_ptr<grpc::Server> recServer;
    const std::string recAddr = startGrpcServer(&recSvc, recServer);
    auto recStub = framedag::recording_agent::RecordingAgent::NewStub(
        grpc::CreateChannel(recAddr, grpc::InsecureChannelCredentials()));

    const std::string bucketDir = (outDir / "hls-bucket").string();
    const std::string playlistPath = bucketDir + "/index.m3u8";
    const std::string metadataPath = bucketDir + "/metadata.json";

    {
        grpc::ClientContext ctx;
        framedag::recording_agent::StartRecordingRequest req;
        req.set_id("rec_hls_1");
        req.set_container("hls");
        req.set_outputpath(bucketDir);
        req.set_segmentdurationsec(1);
        req.mutable_videosource()->set_id("stream_hls");
        req.mutable_videosource()->set_ip("127.0.0.1");
        req.mutable_videosource()->set_port(
            static_cast<int32_t>(mediaServer.getListeningPort()));
        framedag::recording_agent::RecordingInfo rep;
        ASSERT_TRUE(recStub->StartRecording(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.container(), "hls");
        EXPECT_EQ(rep.outputpath(), playlistPath);
        EXPECT_EQ(rep.metadatapath(), metadataPath);
        EXPECT_EQ(rep.status(), "recording");
    }

    std::this_thread::sleep_for(150ms);

    FFmpegFrameEncoder enc(FRAME_FORMAT_H264);
    const int32_t sid = enc.generateStream(160, 120, 15, 300, 1, &h264Src);
    ASSERT_GT(sid, 0);
    for (int i = 0; i < 60; ++i) {
        auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 11));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000 + 90000)};
        Frame vf{};
        vf.format = FRAME_FORMAT_I420;
        vf.payload = reinterpret_cast<uint8_t*>(&raw);
        vf.timeStamp = raw.timestamp;
        vf.additionalInfo.video.width = 160;
        vf.additionalInfo.video.height = 120;
        enc.onFrame(vf);
        std::this_thread::sleep_for(10ms);
    }
    enc.degenerateStream(sid);
    std::this_thread::sleep_for(250ms);

    {
        grpc::ClientContext sctx;
        framedag::IdRequest sreq;
        sreq.set_id("rec_hls_1");
        framedag::recording_agent::RecordingInfo srep;
        ASSERT_TRUE(recStub->StopRecording(&sctx, sreq, &srep).ok());
        EXPECT_EQ(srep.status(), "stopped");
        EXPECT_GT(srep.videoframes(), 0u);
        EXPECT_EQ(srep.metadatapath(), metadataPath);
    }

    ASSERT_TRUE(std::filesystem::exists(playlistPath));
    ASSERT_TRUE(std::filesystem::exists(bucketDir + "/init.mp4"));
    ASSERT_TRUE(std::filesystem::exists(metadataPath));

    std::string playlist;
    {
        std::ifstream in(playlistPath);
        playlist.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    EXPECT_NE(playlist.find("#EXTM3U"), std::string::npos);
    EXPECT_NE(playlist.find("#EXT-X-ENDLIST"), std::string::npos);
    EXPECT_NE(playlist.find("init.mp4"), std::string::npos);
    EXPECT_NE(playlist.find(".m4s"), std::string::npos);

    nlohmann::json meta;
    {
        std::ifstream in(metadataPath);
        in >> meta;
    }
    EXPECT_EQ(meta.value("id", ""), "rec_hls_1");
    EXPECT_EQ(meta.value("container", ""), "hls");
    EXPECT_EQ(meta.value("playlist", ""), playlistPath);
    EXPECT_EQ(meta.value("initSegment", ""), "init.mp4");
    EXPECT_GT(meta.value("startedAtMs", int64_t{0}), 0);
    EXPECT_GE(meta.value("stoppedAtMs", int64_t{0}), meta.value("startedAtMs", int64_t{0}));
    EXPECT_GT(meta.value("videoFrames", uint64_t{0}), 0u);
    ASSERT_TRUE(meta.contains("segments"));
    ASSERT_TRUE(meta["segments"].is_array());
    EXPECT_GE(meta["segments"].size(), 2u);
    uint64_t metadataDurationMs = 0;
    for (const auto& seg : meta["segments"]) {
        const std::string file = seg.value("file", "");
        ASSERT_FALSE(file.empty());
        EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(bucketDir) / file));
        EXPECT_GT(seg.value("durationMs", uint64_t{0}), 0u);
        EXPECT_EQ(seg.value("startMs", uint64_t{0}), metadataDurationMs);
        metadataDurationMs += seg.value("durationMs", uint64_t{0});
    }
    EXPECT_EQ(meta.value("durationMs", uint64_t{0}), metadataDurationMs);

    recSvc.shutdown();
    recServer->Shutdown();
    std::filesystem::remove_all(outDir, ec);
}

TEST(RecordingAgentTest, ValidationLifecycleAndErrorBranches)
{
    framedag_recording::RecordingAgentConfig recCfg;
    const auto outDir = std::filesystem::temp_directory_path() / "framedag_rec_test_err";
    recCfg.defaultOutputDir = outDir.string();
    framedag_recording::RecordingAgentService recSvc(recCfg);
    std::unique_ptr<grpc::Server> recServer;
    const std::string recAddr = startGrpcServer(&recSvc, recServer);
    auto recStub = framedag::recording_agent::RecordingAgent::NewStub(
        grpc::CreateChannel(recAddr, grpc::InsecureChannelCredentials()));

    // Missing both sources.
    {
        grpc::ClientContext ctx;
        framedag::recording_agent::StartRecordingRequest req;
        req.set_id("rec-bad");
        framedag::recording_agent::RecordingInfo rep;
        EXPECT_EQ(recStub->StartRecording(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::INVALID_ARGUMENT);
    }
    // Start using only audio with a derived .webm path, duplicate id rejection, get/list,
    // stop twice and not-found errors.
    {
        grpc::ClientContext ctx;
        framedag::recording_agent::StartRecordingRequest req;
        req.set_id("rec-life");
        req.set_container("webm");
        req.mutable_audiosource()->set_id("audio-src");
        req.mutable_audiosource()->set_ip("127.0.0.1");
        req.mutable_audiosource()->set_port(40000);
        framedag::recording_agent::RecordingInfo rep;
        ASSERT_TRUE(recStub->StartRecording(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.status(), "recording");
        EXPECT_EQ(rep.container(), "webm");
        EXPECT_NE(rep.outputpath().find(".webm"), std::string::npos);
    }
    {
        grpc::ClientContext ctx;
        framedag::recording_agent::StartRecordingRequest req;
        req.set_id("rec-life");
        req.mutable_audiosource()->set_id("audio-src");
        req.mutable_audiosource()->set_ip("127.0.0.1");
        req.mutable_audiosource()->set_port(40000);
        framedag::recording_agent::RecordingInfo rep;
        EXPECT_EQ(recStub->StartRecording(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::ALREADY_EXISTS);
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("rec-life");
        framedag::recording_agent::RecordingInfo rep;
        ASSERT_TRUE(recStub->GetRecording(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "rec-life");
        EXPECT_EQ(rep.status(), "recording");
    }
    {
        grpc::ClientContext ctx;
        framedag::Empty req;
        framedag::recording_agent::RecordingList rep;
        ASSERT_TRUE(recStub->ListRecordings(&ctx, req, &rep).ok());
        EXPECT_GE(rep.recordings_size(), 1);
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("rec-life");
        framedag::recording_agent::RecordingInfo rep;
        ASSERT_TRUE(recStub->StopRecording(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.status(), "stopped");
        grpc::ClientContext ctx2;
        framedag::recording_agent::RecordingInfo rep2;
        ASSERT_TRUE(recStub->StopRecording(&ctx2, req, &rep2).ok());
        EXPECT_EQ(rep2.status(), "stopped");
    }
    // Inference from output extension and explicit containers.
    {
        grpc::ClientContext ctx;
        framedag::recording_agent::StartRecordingRequest req;
        req.set_id("rec-mp4-ext");
        req.set_outputpath((outDir / "explicit.mp4").string());
        req.mutable_videosource()->set_id("video-src");
        req.mutable_videosource()->set_ip("127.0.0.1");
        req.mutable_videosource()->set_port(40001);
        framedag::recording_agent::RecordingInfo rep;
        ASSERT_TRUE(recStub->StartRecording(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.container(), "mp4");
        grpc::ClientContext sctx;
        framedag::IdRequest sreq;
        sreq.set_id("rec-mp4-ext");
        framedag::recording_agent::RecordingInfo srep;
        ASSERT_TRUE(recStub->StopRecording(&sctx, sreq, &srep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("missing-rec");
        framedag::recording_agent::RecordingInfo rep;
        EXPECT_EQ(recStub->StopRecording(&ctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
        grpc::ClientContext gctx;
        EXPECT_EQ(recStub->GetRecording(&gctx, req, &rep).error_code(),
                  grpc::StatusCode::NOT_FOUND);
    }

    recSvc.shutdown();
    recServer->Shutdown();
    std::error_code ec;
    std::filesystem::remove_all(outDir, ec);
}

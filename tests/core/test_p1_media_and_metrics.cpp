// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

#include "FFmpegFrameEncoder.h"
#include "I420Buffer.h"
#include "MediaRecorder.h"
#include "Metrics.h"

extern "C" {
#include <libavformat/avformat.h>
}

using namespace owt_base;

namespace {

std::shared_ptr<I420Buffer> makePattern(int w, int h, uint8_t seed)
{
    auto buf = I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            buf->MutableDataY()[y * buf->StrideY() + x] =
                static_cast<uint8_t>((x * 3 + y + seed) & 0xFF);
        }
    }
    const int cw = buf->ChromaWidth();
    const int ch = buf->ChromaHeight();
    for (int y = 0; y < ch; ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), 112, cw);
        std::memset(buf->MutableDataV() + y * buf->StrideV(), 144, cw);
    }
    return buf;
}

struct FormatCtxDeleter {
    void operator()(AVFormatContext* c) const
    {
        if (c) {
            avformat_close_input(&c);
        }
    }
};
using FormatCtxPtr = std::unique_ptr<AVFormatContext, FormatCtxDeleter>;

struct PacketDeleter {
    void operator()(AVPacket* p) const
    {
        av_packet_free(&p);
    }
};
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;

class CountingDest : public FrameDestination {
public:
    void onFrame(const Frame& f) override
    {
        if (f.payload && f.length > 0) {
            ++frames;
        }
    }
    int frames = 0;
};

std::string httpGet(uint16_t port, const std::string& target, boost::beast::http::status& statusOut)
{
    namespace beast = boost::beast;
    namespace http = beast::http;
    using tcp = boost::asio::ip::tcp;

    boost::asio::io_context ioc;
    tcp::socket socket(ioc);
    socket.connect(tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));
    http::request<http::string_body> req{http::verb::get, target, 11};
    req.set(http::field::host, "127.0.0.1:" + std::to_string(port));
    http::write(socket, req);
    beast::flat_buffer buf;
    http::response<http::string_body> res;
    http::read(socket, buf, res);
    statusOut = res.result();
    beast::error_code ec;
    socket.shutdown(tcp::socket::shutdown_both, ec);
    return res.body();
}

} // namespace

TEST(P1MediaAndMetricsTest, MetricsRegistryAndHttpEndpoint)
{
    MetricsRegistry reg;
    reg.incrementCounter("owt_test_requests_total", 3.0, "Total test requests");
    reg.setGauge("owt_test_active_sessions", 5.0, "Active sessions");
    reg.addGauge("owt_test_active_sessions", -2.0);
    EXPECT_DOUBLE_EQ(reg.getValue("owt_test_requests_total"), 3.0);
    EXPECT_DOUBLE_EQ(reg.getValue("owt_test_active_sessions"), 3.0);

    MetricsHttpServer srv("127.0.0.1", 0, &reg);
    ASSERT_TRUE(srv.start());
    const uint16_t port = srv.listeningPort();
    ASSERT_GT(port, 0u);

    boost::beast::http::status status;
    const std::string metricsBody = httpGet(port, "/metrics", status);
    EXPECT_EQ(status, boost::beast::http::status::ok);
    EXPECT_NE(metricsBody.find("# TYPE owt_test_requests_total counter"), std::string::npos);
    EXPECT_NE(metricsBody.find("owt_test_requests_total 3"), std::string::npos);
    EXPECT_NE(metricsBody.find("# TYPE owt_test_active_sessions gauge"), std::string::npos);
    EXPECT_NE(metricsBody.find("owt_test_active_sessions 3"), std::string::npos);

    const std::string healthBody = httpGet(port, "/health", status);
    EXPECT_EQ(status, boost::beast::http::status::ok);
    EXPECT_NE(healthBody.find("ok"), std::string::npos);

    srv.stop();
}

TEST(P1MediaAndMetricsTest, MediaRecorderMkvVp8OpusAndMp4H264)
{
    // 1. MKV with VP8 video + Opus audio
    const std::string mkvPath = "/tmp/owt_test_p1_rec.mkv";
    std::remove(mkvPath.c_str());
    {
        MediaRecorder::Config cfg;
        cfg.outputPath = mkvPath;
        cfg.recordVideo = true;
        cfg.recordAudio = true;
        MediaRecorder recorder(cfg);
        ASSERT_TRUE(recorder.start());

        FFmpegFrameEncoder encoder(FRAME_FORMAT_VP8);
        const int32_t sid = encoder.generateStream(160, 120, 15, 300, 1, &recorder);
        ASSERT_GT(sid, 0);

        const std::array<uint8_t, 20> opusDummy{0xF8, 0xFF, 0xFE, 1, 2, 3, 4, 5, 6, 7};
        for (int i = 0; i < 6; ++i) {
            auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 17));
            RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000 + 90000)};
            Frame vf{};
            vf.format = FRAME_FORMAT_I420;
            vf.payload = reinterpret_cast<uint8_t*>(&raw);
            vf.timeStamp = raw.timestamp;
            vf.additionalInfo.video.width = 160;
            vf.additionalInfo.video.height = 120;
            encoder.onFrame(vf);

            Frame af{};
            af.format = FRAME_FORMAT_OPUS;
            af.payload = const_cast<uint8_t*>(opusDummy.data());
            af.length = static_cast<uint32_t>(opusDummy.size());
            af.timeStamp = static_cast<uint32_t>(i * 960);
            af.additionalInfo.audio.sampleRate = 48000;
            af.additionalInfo.audio.channels = 2;
            recorder.onFrame(af);
        }

        encoder.degenerateStream(sid);
        recorder.stop();
        EXPECT_GE(recorder.videoFramesWritten(), 1u);
        EXPECT_GE(recorder.audioFramesWritten(), 1u);
    }

    {
        AVFormatContext* rawCtx = nullptr;
        ASSERT_EQ(avformat_open_input(&rawCtx, mkvPath.c_str(), nullptr, nullptr), 0);
        FormatCtxPtr inCtx(rawCtx);
        ASSERT_GE(avformat_find_stream_info(inCtx.get(), nullptr), 0);
        bool sawVp8 = false;
        bool sawOpus = false;
        int videoIdx = -1;
        int audioIdx = -1;
        for (unsigned i = 0; i < inCtx->nb_streams; ++i) {
            const auto id = inCtx->streams[i]->codecpar->codec_id;
            if (id == AV_CODEC_ID_VP8) { sawVp8 = true; videoIdx = static_cast<int>(i); }
            if (id == AV_CODEC_ID_OPUS) { sawOpus = true; audioIdx = static_cast<int>(i); }
        }
        EXPECT_TRUE(sawVp8);
        EXPECT_TRUE(sawOpus);

        PacketPtr pkt(av_packet_alloc());
        ASSERT_NE(pkt, nullptr);
        int vPkts = 0, aPkts = 0;
        while (av_read_frame(inCtx.get(), pkt.get()) >= 0) {
            if (pkt->stream_index == videoIdx) ++vPkts;
            if (pkt->stream_index == audioIdx) ++aPkts;
            av_packet_unref(pkt.get());
        }
        EXPECT_GT(vPkts, 0);
        EXPECT_GT(aPkts, 0);
    }
    std::remove(mkvPath.c_str());

    // 2. Fragmented MP4 with H.264 video
    const std::string mp4Path = "/tmp/owt_test_p1_rec.mp4";
    std::remove(mp4Path.c_str());
    {
        MediaRecorder::Config cfg;
        cfg.outputPath = mp4Path;
        cfg.recordVideo = true;
        cfg.recordAudio = false;
        MediaRecorder recorder(cfg);
        ASSERT_TRUE(recorder.start());

        FFmpegFrameEncoder encoder(FRAME_FORMAT_H264);
        const int32_t sid = encoder.generateStream(160, 120, 15, 300, 1, &recorder);
        ASSERT_GT(sid, 0);

        for (int i = 0; i < 6; ++i) {
            auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 21));
            RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000 + 90000)};
            Frame vf{};
            vf.format = FRAME_FORMAT_I420;
            vf.payload = reinterpret_cast<uint8_t*>(&raw);
            vf.timeStamp = raw.timestamp;
            vf.additionalInfo.video.width = 160;
            vf.additionalInfo.video.height = 120;
            encoder.onFrame(vf);
        }

        encoder.degenerateStream(sid);
        recorder.stop();
        EXPECT_GE(recorder.videoFramesWritten(), 1u);
    }

    {
        AVFormatContext* rawCtx = nullptr;
        ASSERT_EQ(avformat_open_input(&rawCtx, mp4Path.c_str(), nullptr, nullptr), 0);
        FormatCtxPtr inCtx(rawCtx);
        ASSERT_GE(avformat_find_stream_info(inCtx.get(), nullptr), 0);
        bool sawH264 = false;
        for (unsigned i = 0; i < inCtx->nb_streams; ++i) {
            if (inCtx->streams[i]->codecpar->codec_id == AV_CODEC_ID_H264) {
                sawH264 = true;
            }
        }
        EXPECT_TRUE(sawH264);
        PacketPtr pkt(av_packet_alloc());
        ASSERT_NE(pkt, nullptr);
        int pkts = 0;
        while (av_read_frame(inCtx.get(), pkt.get()) >= 0) {
            ++pkts;
            av_packet_unref(pkt.get());
        }
        EXPECT_GT(pkts, 0);
    }
    std::remove(mp4Path.c_str());
}

TEST(P1MediaAndMetricsTest, HwAccelAutoProbeFallsBackCleanlyToSoftware)
{
    FFmpegFrameEncoder encoder(FRAME_FORMAT_H264);
    encoder.setHwAccelMode(HwAccelMode::Auto);
    EXPECT_EQ(encoder.hwAccelMode(), HwAccelMode::Auto);

    CountingDest dest;
    const int32_t sid = encoder.generateStream(160, 120, 15, 300, 1, &dest);
    ASSERT_GT(sid, 0);
    EXPECT_FALSE(encoder.activeEncoderName(sid).empty());

    for (int i = 0; i < 3; ++i) {
        auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 11));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000)};
        Frame vf{};
        vf.format = FRAME_FORMAT_I420;
        vf.payload = reinterpret_cast<uint8_t*>(&raw);
        vf.timeStamp = raw.timestamp;
        vf.additionalInfo.video.width = 160;
        vf.additionalInfo.video.height = 120;
        encoder.onFrame(vf);
    }
    EXPECT_GT(dest.frames, 0);
    encoder.degenerateStream(sid);
}

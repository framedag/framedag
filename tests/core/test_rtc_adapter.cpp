// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <atomic>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include "FFmpegFrameDecoder.h"
#include "FFmpegFrameEncoder.h"
#include "I420Buffer.h"
#include "RtcAdapter.h"


using namespace std::chrono_literals;
using namespace framedag_base;
using namespace rtc_adapter;

namespace {

std::shared_ptr<I420Buffer> makeGradient(int w, int h, uint8_t phase) {
    auto buf = I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            buf->MutableDataY()[y * buf->StrideY() + x] =
                static_cast<uint8_t>((x * 2 + y + phase) & 0xFF);
        }
    }
    const int cw = buf->ChromaWidth();
    const int ch = buf->ChromaHeight();
    for (int y = 0; y < ch; ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), 110, cw);
        std::memset(buf->MutableDataV() + y * buf->StrideV(), 140, cw);
    }
    return buf;
}

class RtpCollector : public AdapterDataListener {
public:
    void onAdapterData(char* data, int len) override {
        if (!data || len < 12) {
            return;
        }
        // Filter out RTCP packets (payload types 200-206 with second byte & 0x7F in 72-78 range).
        const uint8_t pt = static_cast<uint8_t>(data[1]);
        if (pt >= 192 && pt <= 223) {
            return;
        }
        std::scoped_lock lock(mutex);
        rtpPackets.emplace_back(reinterpret_cast<uint8_t*>(data),
                                reinterpret_cast<uint8_t*>(data) + len);
    }

    std::vector<std::vector<uint8_t>> takeAll() {
        std::scoped_lock lock(mutex);
        std::vector<std::vector<uint8_t>> out;
        out.swap(rtpPackets);
        return out;
    }

    std::mutex mutex;
    std::vector<std::vector<uint8_t>> rtpPackets;
};

class NullRtcpListener : public AdapterDataListener {
public:
    void onAdapterData(char*, int) override {}
};

class FrameWaiter : public AdapterFrameListener, public AdapterStatsListener {
public:
    void onAdapterFrame(const Frame& frame) override {
        std::scoped_lock lock(mutex);
        CapturedFrame cf;
        cf.format = frame.format;
        cf.width = frame.additionalInfo.video.width;
        cf.height = frame.additionalInfo.video.height;
        cf.isKeyFrame = frame.additionalInfo.video.isKeyFrame;
        cf.timeStamp = frame.timeStamp;
        cf.payload.assign(frame.payload, frame.payload + frame.length);
        frames.push_back(std::move(cf));
        cv.notify_all();
    }

    void onAdapterStats(const AdapterStats& stat) override {
        std::scoped_lock lock(mutex);
        statsCount++;
        lastStats = stat;
    }

    bool waitForFrames(size_t count, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, timeout, [&]() { return frames.size() >= count; });
    }

    struct CapturedFrame {
        FrameFormat format = FRAME_FORMAT_UNKNOWN;
        uint16_t width = 0;
        uint16_t height = 0;
        bool isKeyFrame = false;
        uint32_t timeStamp = 0;
        std::vector<uint8_t> payload;
    };

    std::mutex mutex;
    std::condition_variable cv;
    std::vector<CapturedFrame> frames;
    int statsCount = 0;
    AdapterStats lastStats{};
};

class EncoderToSender : public FrameDestination {
public:
    explicit EncoderToSender(VideoSendAdapter* s) : sender(s) {}
    void onFrame(const Frame& f) override {
        if (sender) {
            sender->onFrame(f);
        }
    }
    VideoSendAdapter* sender;
};

class DecodedSink : public FrameDestination {
public:
    void onFrame(const Frame& f) override {
        if (f.format == FRAME_FORMAT_I420 && f.payload) {
            const auto* raw = reinterpret_cast<const RawVideoFrame*>(f.payload);
            if (raw && raw->buffer) {
                ++decodedCount;
                lastWidth = raw->width();
                lastHeight = raw->height();
            }
        }
    }
    int decodedCount = 0;
    int lastWidth = 0;
    int lastHeight = 0;
};

} // namespace

TEST(RtcAdapterTest, VideoSendReceiveAndDecodeRoundTrip) {
    auto adapter = RtcAdapterFactory::CreateUnique();
    ASSERT_NE(adapter, nullptr);

    RtpCollector rtpCollector;
    RtcAdapter::Config sendCfg{};
    sendCfg.rtp_listener = &rtpCollector;
    sendCfg.bandwidth_estimation = false;

    auto sender = adapter->makeVideoSender(sendCfg);
    ASSERT_NE(sender, nullptr);
    const uint32_t ssrc = sender->ssrc();
    ASSERT_NE(ssrc, 0u);

    NullRtcpListener rtcpSink;
    FrameWaiter frameWaiter;
    RtcAdapter::Config recvCfg{};
    recvCfg.ssrc = ssrc;
    recvCfg.rtp_listener = &rtcpSink;
    recvCfg.frame_listener = &frameWaiter;
    recvCfg.stats_listener = &frameWaiter;

    auto receiver = adapter->makeVideoReceiver(recvCfg);
    ASSERT_NE(receiver, nullptr);

    FFmpegFrameEncoder encoder(FRAME_FORMAT_VP8);
    EncoderToSender bridge(sender.get());
    const int32_t streamId = encoder.generateStream(320, 240, 30, 500, 1, &bridge);
    ASSERT_GT(streamId, 0);

    // Encode and packetize 5 VP8 frames; feed captured RTP packets into WebRTC M161 receiver.
    for (int i = 0; i < 5; ++i) {
        auto buf = makeGradient(320, 240, static_cast<uint8_t>(i * 12));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 3000 + 90000)};
        Frame f{};
        f.format = FRAME_FORMAT_I420;
        f.payload = reinterpret_cast<uint8_t*>(&raw);
        f.timeStamp = raw.timestamp;
        f.additionalInfo.video.width = 320;
        f.additionalInfo.video.height = 240;
        encoder.onFrame(f);

        auto pkts = rtpCollector.takeAll();
        ASSERT_FALSE(pkts.empty());
        for (auto& pkt : pkts) {
            receiver->onRtpData(reinterpret_cast<char*>(pkt.data()), static_cast<int>(pkt.size()));
        }
    }

    ASSERT_TRUE(frameWaiter.waitForFrames(1, 5s));

    FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(FRAME_FORMAT_VP8));
    DecodedSink decodedSink;
    decoder.addVideoDestination(&decodedSink);

    {
        std::scoped_lock lock(frameWaiter.mutex);
        ASSERT_FALSE(frameWaiter.frames.empty());
        EXPECT_EQ(frameWaiter.frames.front().format, FRAME_FORMAT_VP8);
        EXPECT_TRUE(frameWaiter.frames.front().isKeyFrame);

        for (auto& cf : frameWaiter.frames) {
            Frame f{};
            f.format = cf.format;
            f.payload = cf.payload.data();
            f.length = static_cast<uint32_t>(cf.payload.size());
            f.timeStamp = cf.timeStamp;
            f.additionalInfo.video.width = cf.width;
            f.additionalInfo.video.height = cf.height;
            f.additionalInfo.video.isKeyFrame = cf.isKeyFrame;
            decoder.onFrame(f);
        }
    }

    EXPECT_GE(decodedSink.decodedCount, 1);
    EXPECT_EQ(decodedSink.lastWidth, 320);
    EXPECT_EQ(decodedSink.lastHeight, 240);

    encoder.degenerateStream(streamId);
}

TEST(RtcAdapterTest, AudioSendProducesRtpPacket) {
    auto adapter = RtcAdapterFactory::CreateUnique();
    ASSERT_NE(adapter, nullptr);

    RtpCollector rtpCollector;
    RtcAdapter::Config sendCfg{};
    sendCfg.rtp_listener = &rtpCollector;

    auto audioSender = adapter->makeAudioSender(sendCfg);
    ASSERT_NE(audioSender, nullptr);
    const uint32_t ssrc = audioSender->ssrc();
    ASSERT_NE(ssrc, 0u);

    // Send a dummy Opus packet payload (non-RTP frame path).
    std::array<uint8_t, 20> opusPayload{0xF8, 0xFF, 0xFE, 1, 2, 3, 4, 5, 6, 7};
    Frame af{};
    af.format = FRAME_FORMAT_OPUS;
    af.payload = opusPayload.data();
    af.length = static_cast<uint32_t>(opusPayload.size());
    af.timeStamp = 960;
    af.additionalInfo.audio.isRtpPacket = 0;
    audioSender->onFrame(af);

    auto pkts = rtpCollector.takeAll();
    ASSERT_EQ(pkts.size(), 1u);
    ASSERT_GE(pkts[0].size(), 12u + opusPayload.size());

    // Verify RTP header SSRC matches AudioSendAdapter::ssrc().
    const uint32_t pktSsrc =
        (static_cast<uint32_t>(pkts[0][8]) << 24) |
        (static_cast<uint32_t>(pkts[0][9]) << 16) |
        (static_cast<uint32_t>(pkts[0][10]) << 8) |
        static_cast<uint32_t>(pkts[0][11]);
    EXPECT_EQ(pktSsrc, ssrc);
}

TEST(RtcAdapterTest, AudioSendRtpPassthroughSeqNoAndImmutability) {
    auto adapter = RtcAdapterFactory::CreateUnique();
    ASSERT_NE(adapter, nullptr);

    RtpCollector rtpCollector;
    RtcAdapter::Config sendCfg{};
    sendCfg.rtp_listener = &rtpCollector;

    auto audioSender = adapter->makeAudioSender(sendCfg);
    ASSERT_NE(audioSender, nullptr);

    auto makeRtp = [](uint16_t seq) {
        std::vector<uint8_t> pkt(20, 0x42);
        pkt[0] = 0x80; // V=2
        pkt[1] = 120;  // Opus
        pkt[2] = static_cast<uint8_t>((seq >> 8) & 0xFF);
        pkt[3] = static_cast<uint8_t>(seq & 0xFF);
        return pkt;
    };

    for (uint16_t seq : {uint16_t{255}, uint16_t{256}, uint16_t{257}}) {
        auto pkt = makeRtp(seq);
        const auto original = pkt;
        Frame af{};
        af.format = FRAME_FORMAT_OPUS;
        af.payload = pkt.data();
        af.length = static_cast<uint32_t>(pkt.size());
        af.additionalInfo.audio.isRtpPacket = 1;
        audioSender->onFrame(af);
        // Caller buffer must remain untouched.
        EXPECT_EQ(pkt, original);
    }

    auto out = rtpCollector.takeAll();
    ASSERT_EQ(out.size(), 3u);
    auto readSeq = [](const std::vector<uint8_t>& p) -> uint16_t {
        return static_cast<uint16_t>((static_cast<uint16_t>(p[2]) << 8) | p[3]);
    };
    EXPECT_EQ(readSeq(out[0]), 255u);
    EXPECT_EQ(readSeq(out[1]), 256u);
    EXPECT_EQ(readSeq(out[2]), 257u);
}

TEST(RtcAdapterTest, VideoSendAudSeiFilterDoesNotMutateCallerBuffer) {
    auto adapter = RtcAdapterFactory::CreateUnique();
    ASSERT_NE(adapter, nullptr);

    RtpCollector rtpCollector;
    RtcAdapter::Config sendCfg{};
    sendCfg.rtp_listener = &rtpCollector;

    auto sender = adapter->makeVideoSender(sendCfg);
    ASSERT_NE(sender, nullptr);

    // Annex-B H.264 buffer with AUD (type 9), SEI (type 6), SPS (type 7), PPS (type 8), IDR (type 5).
    std::vector<uint8_t> h264 = {
        0, 0, 0, 1, 0x09, 0xF0,
        0, 0, 0, 1, 0x06, 0x05, 0x01, 0xAA,
        0, 0, 0, 1, 0x67, 0x42, 0xE0, 0x1E,
        0, 0, 0, 1, 0x68, 0xCE, 0x3C, 0x80,
        0, 0, 0, 1, 0x65, 0x88, 0x84, 0x00, 0x11, 0x22,
    };
    const auto original = h264;

    Frame vf{};
    vf.format = FRAME_FORMAT_H264;
    vf.payload = h264.data();
    vf.length = static_cast<uint32_t>(h264.size());
    vf.timeStamp = 90000;
    vf.additionalInfo.video.width = 160;
    vf.additionalInfo.video.height = 120;
    vf.additionalInfo.video.isKeyFrame = true;
    sender->onFrame(vf);

    EXPECT_EQ(h264, original);
    EXPECT_FALSE(rtpCollector.takeAll().empty());
}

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
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "FFmpegFrameDecoder.h"
#include "FFmpegFrameEncoder.h"
#include "I420Buffer.h"
#include "WebRtcTransport.h"


using namespace std::chrono_literals;
using namespace framedag_base;
using namespace framedag_webrtc;

namespace {

std::shared_ptr<I420Buffer> makePattern(int w, int h, uint8_t seed) {
    auto buf = I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            buf->MutableDataY()[y * buf->StrideY() + x] =
                static_cast<uint8_t>((x + y * 2 + seed) & 0xFF);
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

class DecodedWaiter : public FrameDestination {
public:
    void onFrame(const Frame& f) override {
        if (f.format != FRAME_FORMAT_I420 || !f.payload) return;
        const auto* raw = reinterpret_cast<const RawVideoFrame*>(f.payload);
        if (!raw || !raw->buffer) return;
        std::scoped_lock lock(mtx);
        ++count;
        width = raw->width();
        height = raw->height();
        cv.notify_all();
    }
    bool waitFor(int target, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() { return count >= target; });
    }
    std::mutex mtx;
    std::condition_variable cv;
    int count = 0;
    int width = 0;
    int height = 0;
};

class AudioWaiter : public FrameDestination {
public:
    void onFrame(const Frame& f) override {
        std::scoped_lock lock(mtx);
        ++count;
        lastFormat = f.format;
        lastLen = f.length;
        cv.notify_all();
    }
    bool waitFor(int target, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() { return count >= target; });
    }
    std::mutex mtx;
    std::condition_variable cv;
    int count = 0;
    FrameFormat lastFormat = FRAME_FORMAT_UNKNOWN;
    uint32_t lastLen = 0;
};

} // namespace

TEST(WebRtcE2ETest, FullLoopbackIceDtlsSrtpVideoAndAudio) {
    std::mutex mtx;
    std::condition_variable cv;
    bool readyA = false;
    bool readyB = false;
    std::string failReason;

    std::unique_ptr<WebRtcTransport> peerA;
    std::unique_ptr<WebRtcTransport> peerB;

    WebRtcTransport::Config cfgA;
    cfgA.transportId = "peerA";
    cfgA.includeLoopback = true;
    cfgA.cert = DtlsCertificate::generate();

    WebRtcTransport::Config cfgB;
    cfgB.transportId = "peerB";
    cfgB.includeLoopback = true;
    cfgB.cert = DtlsCertificate::generate();

    WebRtcTransport::Callbacks cbsA;
    cbsA.onLocalCandidate = [&](const std::string& cand) {
        if (peerB) peerB->addRemoteCandidate(cand);
    };
    cbsA.onTransportReady = [&]() {
        std::scoped_lock lock(mtx);
        readyA = true;
        cv.notify_all();
    };
    cbsA.onTransportFailed = [&](const std::string& r) {
        std::scoped_lock lock(mtx);
        failReason = "A: " + r;
        cv.notify_all();
    };

    WebRtcTransport::Callbacks cbsB;
    cbsB.onLocalCandidate = [&](const std::string& cand) {
        if (peerA) peerA->addRemoteCandidate(cand);
    };
    cbsB.onTransportReady = [&]() {
        std::scoped_lock lock(mtx);
        readyB = true;
        cv.notify_all();
    };
    cbsB.onTransportFailed = [&](const std::string& r) {
        std::scoped_lock lock(mtx);
        failReason = "B: " + r;
        cv.notify_all();
    };

    peerA = std::make_unique<WebRtcTransport>(cfgA, std::move(cbsA));
    peerB = std::make_unique<WebRtcTransport>(cfgB, std::move(cbsB));

    std::vector<LocalTrackOffer> tracks;
    tracks.push_back(LocalTrackOffer{MediaKind::Audio, "0", "", MediaDirection::SendOnly, 0, "peerA", {}});
    tracks.push_back(LocalTrackOffer{MediaKind::Video, "1", "", MediaDirection::SendOnly, 0, "peerA", {}});

    std::string offerSdp = peerA->createOffer(tracks);
    ASSERT_FALSE(offerSdp.empty());

    std::string answerSdp;
    ASSERT_TRUE(peerB->processSignalingOffer(offerSdp, &answerSdp));
    ASSERT_FALSE(answerSdp.empty());
    ASSERT_TRUE(peerA->processSignalingAnswer(answerSdp));

    {
        std::unique_lock<std::mutex> lock(mtx);
        ASSERT_TRUE(cv.wait_for(lock, 10s, [&]() {
            return (readyA && readyB) || !failReason.empty();
        })) << "Timed out waiting for ICE+DTLS-SRTP ready (readyA=" << readyA << ", readyB=" << readyB << ")";
        ASSERT_TRUE(failReason.empty()) << failReason;
    }

    // Hook Peer B inbound video -> FFmpeg VP8 decoder -> DecodedWaiter
    FrameSource* inVideo = peerB->getInboundTrackSource("1");
    FrameDestination* outVideo = peerA->getOutboundTrackDest("1");
    ASSERT_NE(inVideo, nullptr);
    ASSERT_NE(outVideo, nullptr);

    FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(FRAME_FORMAT_VP8));
    DecodedWaiter decodedWaiter;
    inVideo->addVideoDestination(&decoder);
    decoder.addVideoDestination(&decodedWaiter);

    // Hook Peer B inbound audio -> AudioWaiter
    FrameSource* inAudio = peerB->getInboundTrackSource("0");
    FrameDestination* outAudio = peerA->getOutboundTrackDest("0");
    ASSERT_NE(inAudio, nullptr);
    ASSERT_NE(outAudio, nullptr);
    AudioWaiter audioWaiter;
    inAudio->addAudioDestination(&audioWaiter);

    // Encode and send 6 VP8 frames + 3 Opus payloads over live ICE/DTLS/SRTP
    FFmpegFrameEncoder encoder(FRAME_FORMAT_VP8);
    const int32_t streamId = encoder.generateStream(320, 240, 30, 500, 1, outVideo);
    ASSERT_GT(streamId, 0);

    for (int i = 0; i < 6; ++i) {
        auto buf = makePattern(320, 240, static_cast<uint8_t>(i * 15));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 3000 + 90000)};
        Frame vf{};
        vf.format = FRAME_FORMAT_I420;
        vf.payload = reinterpret_cast<uint8_t*>(&raw);
        vf.timeStamp = raw.timestamp;
        vf.additionalInfo.video.width = 320;
        vf.additionalInfo.video.height = 240;
        encoder.onFrame(vf);
        std::this_thread::sleep_for(15ms);
    }

    std::array<uint8_t, 16> opusData{0xF8, 0xFF, 0xFE, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    for (int i = 0; i < 3; ++i) {
        Frame af{};
        af.format = FRAME_FORMAT_OPUS;
        af.payload = opusData.data();
        af.length = static_cast<uint32_t>(opusData.size());
        af.timeStamp = static_cast<uint32_t>(i * 960);
        af.additionalInfo.audio.isRtpPacket = 0;
        outAudio->onFrame(af);
        std::this_thread::sleep_for(10ms);
    }

    ASSERT_TRUE(decodedWaiter.waitFor(1, 5s));
    EXPECT_EQ(decodedWaiter.width, 320);
    EXPECT_EQ(decodedWaiter.height, 240);

    ASSERT_TRUE(audioWaiter.waitFor(1, 5s));
    EXPECT_EQ(audioWaiter.lastFormat, FRAME_FORMAT_OPUS);
    EXPECT_EQ(audioWaiter.lastLen, opusData.size());

    encoder.degenerateStream(streamId);
    peerB->close();
    peerA->close();
}

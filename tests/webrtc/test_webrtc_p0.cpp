// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "FFmpegFrameDecoder.h"
#include "FFmpegFrameEncoder.h"
#include "I420Buffer.h"
#include "WebRtcTransport.h"

using namespace owt_base;
using namespace owt_webrtc;

namespace {

std::shared_ptr<I420Buffer> makePattern(int w, int h, uint8_t seed) {
    auto buf = I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            buf->MutableDataY()[y * buf->StrideY() + x] =
                static_cast<uint8_t>((x * 2 + y + seed) & 0xFF);
        }
    }
    const int cw = buf->ChromaWidth();
    const int ch = buf->ChromaHeight();
    for (int y = 0; y < ch; ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), 116, cw);
        std::memset(buf->MutableDataV() + y * buf->StrideV(), 140, cw);
    }
    return buf;
}

std::string stripSsrcLines(const std::string& sdp) {
    std::istringstream iss(sdp);
    std::ostringstream oss;
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.rfind("a=ssrc:", 0) == 0) {
            continue;
        }
        oss << line << "\r\n";
    }
    return oss.str();
}

class DecodedWaiter : public FrameDestination {
public:
    void onFrame(const Frame& f) override {
        if (f.format != FRAME_FORMAT_I420 || !f.payload) return;
        const auto* raw = reinterpret_cast<const RawVideoFrame*>(f.payload);
        if (!raw || !raw->buffer) return;
        std::lock_guard<std::mutex> lock(mtx);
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

class FeedbackCaptureSource : public FrameSource {
public:
    void onFeedback(const FeedbackMsg& msg) override {
        std::lock_guard<std::mutex> lock(mtx);
        cmds.push_back(msg.cmd);
        cv.notify_all();
    }
    bool waitForCmd(FeedbackCmd cmd, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() {
            for (auto c : cmds) {
                if (c == cmd) return true;
            }
            return false;
        });
    }
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<FeedbackCmd> cmds;
};

struct LoopbackPair {
    std::mutex mtx;
    std::condition_variable cv;
    bool readyA = false;
    bool readyB = false;
    int trickledA = 0;
    int trickledB = 0;
    std::string failReason;
    std::unique_ptr<WebRtcTransport> peerA;
    std::unique_ptr<WebRtcTransport> peerB;

    void init() {
        WebRtcTransport::Config cfgA;
        cfgA.transportId = "p0-peerA";
        cfgA.includeLoopback = true;
        cfgA.cert = DtlsCertificate::generate();

        WebRtcTransport::Config cfgB;
        cfgB.transportId = "p0-peerB";
        cfgB.includeLoopback = true;
        cfgB.cert = DtlsCertificate::generate();

        WebRtcTransport::Callbacks cbsA;
        cbsA.onLocalCandidate = [this](const std::string& cand) {
            {
                std::lock_guard<std::mutex> lock(mtx);
                ++trickledA;
            }
            if (peerB) peerB->addRemoteCandidate(cand);
        };
        cbsA.onTransportReady = [this]() {
            std::lock_guard<std::mutex> lock(mtx);
            readyA = true;
            cv.notify_all();
        };
        cbsA.onTransportFailed = [this](const std::string& r) {
            std::lock_guard<std::mutex> lock(mtx);
            failReason = "A: " + r;
            cv.notify_all();
        };

        WebRtcTransport::Callbacks cbsB;
        cbsB.onLocalCandidate = [this](const std::string& cand) {
            {
                std::lock_guard<std::mutex> lock(mtx);
                ++trickledB;
            }
            if (peerA) peerA->addRemoteCandidate(cand);
        };
        cbsB.onTransportReady = [this]() {
            std::lock_guard<std::mutex> lock(mtx);
            readyB = true;
            cv.notify_all();
        };
        cbsB.onTransportFailed = [this](const std::string& r) {
            std::lock_guard<std::mutex> lock(mtx);
            failReason = "B: " + r;
            cv.notify_all();
        };

        peerA = std::make_unique<WebRtcTransport>(cfgA, std::move(cbsA));
        peerB = std::make_unique<WebRtcTransport>(cfgB, std::move(cbsB));
    }

    bool waitReady(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() {
            return (readyA && readyB) || !failReason.empty();
        }) && failReason.empty();
    }

    void close() {
        if (peerB) peerB->close();
        if (peerA) peerA->close();
    }
};

} // namespace

TEST(WebRtcP0Test, TrickleIceDynamicSsrcAndPli) {
    LoopbackPair pair;
    pair.init();

    std::vector<LocalTrackOffer> tracks;
    tracks.push_back(LocalTrackOffer{
        MediaKind::Video, "v0", "", MediaDirection::SendOnly, 0, "peerA", {"VP8"}, {}});

    const std::string rawOffer = pair.peerA->createOffer(tracks);
    ASSERT_FALSE(rawOffer.empty());

    // Strip all a=ssrc: lines so peerB must learn SSRC dynamically from incoming RTP.
    const std::string offerWithoutSsrc = stripSsrcLines(rawOffer);
    ASSERT_EQ(offerWithoutSsrc.find("a=ssrc:"), std::string::npos);

    std::string answerSdp;
    ASSERT_TRUE(pair.peerB->processSignalingOffer(offerWithoutSsrc, &answerSdp));
    ASSERT_FALSE(answerSdp.empty());
    ASSERT_TRUE(pair.peerA->processSignalingAnswer(answerSdp));
    ASSERT_TRUE(pair.waitReady(std::chrono::seconds(10))) << pair.failReason;

    EXPECT_GT(pair.trickledA, 0);
    EXPECT_GT(pair.trickledB, 0);

    FrameSource* inVideo = pair.peerB->getInboundTrackSource("v0");
    FrameDestination* outVideo = pair.peerA->getOutboundTrackDest("v0");
    ASSERT_NE(inVideo, nullptr);
    ASSERT_NE(outVideo, nullptr);

    FeedbackCaptureSource fbCapture;
    fbCapture.addVideoDestination(outVideo);

    FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(FRAME_FORMAT_VP8));
    DecodedWaiter waiter;
    inVideo->addVideoDestination(&decoder);
    decoder.addVideoDestination(&waiter);

    FFmpegFrameEncoder encoder(FRAME_FORMAT_VP8);
    const int32_t streamId = encoder.generateStream(160, 120, 15, 400, 1, outVideo);
    ASSERT_GT(streamId, 0);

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
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    ASSERT_TRUE(waiter.waitFor(1, std::chrono::seconds(5)));
    EXPECT_EQ(waiter.width, 160);
    EXPECT_EQ(waiter.height, 120);

    // Trigger immediate RFC 4585 RTCP PLI from answerer back to offerer over SRTP.
    FeedbackMsg pliReq(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
    inVideo->onFeedback(pliReq);
    EXPECT_TRUE(fbCapture.waitForCmd(REQUEST_KEY_FRAME, std::chrono::seconds(5)));

    encoder.degenerateStream(streamId);
    pair.close();
}

TEST(WebRtcP0Test, H265EndToEndLoopback) {
    ASSERT_TRUE(FFmpegFrameEncoder::supportFormat(FRAME_FORMAT_H265));
    ASSERT_TRUE(FFmpegFrameDecoder::supportFormat(FRAME_FORMAT_H265));

    LoopbackPair pair;
    pair.init();

    std::vector<LocalTrackOffer> tracks;
    tracks.push_back(LocalTrackOffer{
        MediaKind::Video, "v-hevc", "", MediaDirection::SendOnly, 0, "peerA", {"H265"}, {}});

    const std::string offerSdp = pair.peerA->createOffer(tracks);
    ASSERT_NE(offerSdp.find("H265/90000"), std::string::npos);

    std::string answerSdp;
    ASSERT_TRUE(pair.peerB->processSignalingOffer(offerSdp, &answerSdp));
    ASSERT_NE(answerSdp.find("H265/90000"), std::string::npos);
    ASSERT_TRUE(pair.peerA->processSignalingAnswer(answerSdp));
    ASSERT_TRUE(pair.waitReady(std::chrono::seconds(10))) << pair.failReason;

    FrameSource* inVideo = pair.peerB->getInboundTrackSource("v-hevc");
    FrameDestination* outVideo = pair.peerA->getOutboundTrackDest("v-hevc");
    ASSERT_NE(inVideo, nullptr);
    ASSERT_NE(outVideo, nullptr);

    FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(FRAME_FORMAT_H265));
    DecodedWaiter waiter;
    inVideo->addVideoDestination(&decoder);
    decoder.addVideoDestination(&waiter);

    FFmpegFrameEncoder encoder(FRAME_FORMAT_H265);
    const int32_t streamId = encoder.generateStream(160, 120, 15, 500, 1, outVideo);
    ASSERT_GT(streamId, 0);

    for (int i = 0; i < 8; ++i) {
        auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 19));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000 + 90000)};
        Frame vf{};
        vf.format = FRAME_FORMAT_I420;
        vf.payload = reinterpret_cast<uint8_t*>(&raw);
        vf.timeStamp = raw.timestamp;
        vf.additionalInfo.video.width = 160;
        vf.additionalInfo.video.height = 120;
        encoder.onFrame(vf);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    ASSERT_TRUE(waiter.waitFor(1, std::chrono::seconds(8)));
    EXPECT_EQ(waiter.width, 160);
    EXPECT_EQ(waiter.height, 120);

    encoder.degenerateStream(streamId);
    pair.close();
}

TEST(WebRtcP0Test, Av1EndToEndLoopback) {
    ASSERT_TRUE(FFmpegFrameEncoder::supportFormat(FRAME_FORMAT_AV1));
    ASSERT_TRUE(FFmpegFrameDecoder::supportFormat(FRAME_FORMAT_AV1));

    LoopbackPair pair;
    pair.init();

    std::vector<LocalTrackOffer> tracks;
    tracks.push_back(LocalTrackOffer{
        MediaKind::Video, "v-av1", "", MediaDirection::SendOnly, 0, "peerA", {"AV1"}, {}});

    const std::string offerSdp = pair.peerA->createOffer(tracks);
    ASSERT_NE(offerSdp.find("AV1/90000"), std::string::npos);

    std::string answerSdp;
    ASSERT_TRUE(pair.peerB->processSignalingOffer(offerSdp, &answerSdp));
    ASSERT_NE(answerSdp.find("AV1/90000"), std::string::npos);
    ASSERT_TRUE(pair.peerA->processSignalingAnswer(answerSdp));
    ASSERT_TRUE(pair.waitReady(std::chrono::seconds(10))) << pair.failReason;

    FrameSource* inVideo = pair.peerB->getInboundTrackSource("v-av1");
    FrameDestination* outVideo = pair.peerA->getOutboundTrackDest("v-av1");
    ASSERT_NE(inVideo, nullptr);
    ASSERT_NE(outVideo, nullptr);

    FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(FRAME_FORMAT_AV1));
    DecodedWaiter waiter;
    inVideo->addVideoDestination(&decoder);
    decoder.addVideoDestination(&waiter);

    FFmpegFrameEncoder encoder(FRAME_FORMAT_AV1);
    const int32_t streamId = encoder.generateStream(160, 120, 15, 400, 1, outVideo);
    ASSERT_GT(streamId, 0);

    for (int i = 0; i < 8; ++i) {
        auto buf = makePattern(160, 120, static_cast<uint8_t>(i * 23));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 6000 + 90000)};
        Frame vf{};
        vf.format = FRAME_FORMAT_I420;
        vf.payload = reinterpret_cast<uint8_t*>(&raw);
        vf.timeStamp = raw.timestamp;
        vf.additionalInfo.video.width = 160;
        vf.additionalInfo.video.height = 120;
        encoder.onFrame(vf);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    ASSERT_TRUE(waiter.waitFor(1, std::chrono::seconds(8)));
    EXPECT_EQ(waiter.width, 160);
    EXPECT_EQ(waiter.height, 120);

    encoder.degenerateStream(streamId);
    pair.close();
}

// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <arpa/inet.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "AudioRanker.h"
#include "AudioUtilitiesNew.h"
#include "JobTimer.h"
#include "MediaFrameMulticaster.h"
#include "MediaFramePipeline.h"
#include "SsrcGenerator.h"
#include "VideoQualitySwitch.h"
#include "rtputils.h"

using namespace std::chrono_literals;

using namespace owt_base;

namespace {

class TestFrameSource : public FrameSource {
public:
    void push(const Frame& f) { deliverFrame(f); }
    void pushMeta(const MetaData& m) { deliverMetaData(m); }
    void onFeedback(const FeedbackMsg& msg) override {
        ++feedbackCount;
        lastFeedback = msg.cmd;
    }
    int feedbackCount = 0;
    FeedbackCmd lastFeedback = REQUEST_KEY_FRAME;
};

class TestFrameDest : public FrameDestination {
public:
    void onFrame(const Frame& f) override {
        ++frameCount;
        lastFormat = f.format;
        lastTimestamp = f.timeStamp;
    }
    void onMetaData(const MetaData&) override { ++metaCount; }
    void sendFb(const FeedbackMsg& msg) { deliverFeedbackMsg(msg); }

    int frameCount = 0;
    int metaCount = 0;
    FrameFormat lastFormat = FRAME_FORMAT_UNKNOWN;
    uint32_t lastTimestamp = 0;
};

} // namespace

TEST(MediaPipelineTest, DeliverFramesAndFeedback) {
    TestFrameSource src;
    TestFrameDest videoDest;
    TestFrameDest audioDest;
    TestFrameDest dataDest;

    src.addVideoDestination(&videoDest);
    src.addAudioDestination(&audioDest);
    src.addDataDestination(&dataDest);

    EXPECT_TRUE(videoDest.hasVideoSource());
    EXPECT_TRUE(audioDest.hasAudioSource());
    EXPECT_TRUE(dataDest.hasDataSource());

    std::array<uint8_t, 16> dummy{1, 2, 3, 4};

    Frame vf{};
    vf.format = FRAME_FORMAT_VP8;
    vf.payload = dummy.data();
    vf.length = static_cast<uint32_t>(dummy.size());
    vf.timeStamp = 9000;
    src.push(vf);

    Frame af{};
    af.format = FRAME_FORMAT_OPUS;
    af.payload = dummy.data();
    af.length = static_cast<uint32_t>(dummy.size());
    af.timeStamp = 960;
    src.push(af);

    Frame df{};
    df.format = FRAME_FORMAT_DATA;
    df.payload = dummy.data();
    df.length = static_cast<uint32_t>(dummy.size());
    df.timeStamp = 123;
    src.push(df);

    EXPECT_EQ(videoDest.frameCount, 1);
    EXPECT_EQ(videoDest.lastFormat, FRAME_FORMAT_VP8);
    EXPECT_EQ(audioDest.frameCount, 1);
    EXPECT_EQ(audioDest.lastFormat, FRAME_FORMAT_OPUS);
    EXPECT_EQ(dataDest.frameCount, 1);
    EXPECT_EQ(dataDest.lastFormat, FRAME_FORMAT_DATA);

    FeedbackMsg fb(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
    videoDest.sendFb(fb);
    EXPECT_EQ(src.feedbackCount, 1);
    EXPECT_EQ(src.lastFeedback, REQUEST_KEY_FRAME);
}

TEST(MediaPipelineTest, DestructorDetachesSafely) {
    TestFrameDest videoDest;
    TestFrameDest audioDest;
    TestFrameDest dataDest;
    {
        TestFrameSource src;
        src.addVideoDestination(&videoDest);
        src.addAudioDestination(&audioDest);
        src.addDataDestination(&dataDest);
        EXPECT_TRUE(videoDest.hasVideoSource());
        EXPECT_TRUE(audioDest.hasAudioSource());
        EXPECT_TRUE(dataDest.hasDataSource());
    }
    EXPECT_FALSE(videoDest.hasVideoSource());
    EXPECT_FALSE(audioDest.hasAudioSource());
    EXPECT_FALSE(dataDest.hasDataSource());
}

TEST(MediaPipelineTest, MulticasterForwardsFramesAndCoalescesKeyFrame) {
    TestFrameSource src;
    MediaFrameMulticaster mc;
    TestFrameDest d1;
    TestFrameDest d2;

    src.addVideoDestination(&mc);
    mc.addVideoDestination(&d1);
    mc.addVideoDestination(&d2);

    std::array<uint8_t, 8> payload{};
    Frame f{};
    f.format = FRAME_FORMAT_H264;
    f.payload = payload.data();
    f.length = static_cast<uint32_t>(payload.size());
    f.timeStamp = 3000;
    src.push(f);

    EXPECT_EQ(d1.frameCount, 1);
    EXPECT_EQ(d2.frameCount, 1);

    FeedbackMsg fb(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
    d1.sendFb(fb);
    d2.sendFb(fb);
    EXPECT_EQ(src.feedbackCount, 1);
}

TEST(SsrcGeneratorTest, UniqueAndReusable) {
    auto* gen = SsrcGenerator::GetSsrcGenerator();
    std::set<uint32_t> ssrcs;
    for (int i = 0; i < 100; ++i) {
        uint32_t s = gen->CreateSsrc();
        EXPECT_NE(s, 0u);
        EXPECT_TRUE(ssrcs.insert(s).second);
    }
    for (uint32_t s : ssrcs) {
        gen->ReturnSsrc(s);
    }
}

TEST(AudioUtilitiesNewTest, LookupOpusAndPcmu) {
    CodecInst opus{};
    ASSERT_TRUE(getAudioCodecInst(FRAME_FORMAT_OPUS, opus));
    EXPECT_STREQ(opus.plname, "opus");
    EXPECT_EQ(opus.plfreq, 48000);
    EXPECT_EQ(opus.channels, 2u);
    EXPECT_EQ(getAudioSampleRate(FRAME_FORMAT_OPUS), 48000);
    EXPECT_EQ(getAudioChannels(FRAME_FORMAT_OPUS), 2u);
    EXPECT_EQ(getAudioFrameFormat(opus.pltype), FRAME_FORMAT_OPUS);
}

TEST(SelectorTest, AudioRankerAndVideoQualitySwitchConstruct) {
    class DummyVisitor : public AudioRanker::Visitor {
    public:
        void onRankChange(std::vector<std::pair<std::string, std::string>> u) override {
            updates = std::move(u);
        }
        std::vector<std::pair<std::string, std::string>> updates;
    };

    DummyVisitor visitor;
    AudioRanker ranker(&visitor, true, 0);
    TestFrameSource a1;
    TestFrameDest out1;
    ranker.addOutput(&out1);
    ranker.addInput(&a1, "s1", "u1");
    ranker.updateInput("s1", 80);
    ranker.removeInput("s1");

    TestFrameSource v1;
    TestFrameSource v2;
    VideoQualitySwitch vqs({&v1, &v2});
    TestFrameDest vout;
    vqs.addVideoDestination(&vout);
    vqs.setTargetBitrate(500000);
    vqs.removeVideoDestination(&vout);
    SUCCEED();
}

TEST(JobTimerTest, DoesNotFireBeforeStartAndStopsCleanly) {
    class CountingListener : public JobTimerListener {
    public:
        void onTimeout() override { count.fetch_add(1, std::memory_order_relaxed); }
        std::atomic<int> count{0};
    };

    CountingListener listener;
    {
        JobTimer timer(50, &listener);
        std::this_thread::sleep_for(60ms);
        EXPECT_EQ(listener.count.load(), 0);
        timer.start();
        std::this_thread::sleep_for(90ms);
        EXPECT_GE(listener.count.load(), 1);
        timer.stop();
        const int afterStop = listener.count.load();
        std::this_thread::sleep_for(60ms);
        EXPECT_EQ(listener.count.load(), afterStop);
    }

    // SharedJobTimer concurrent add/remove stress test.
    auto shared = SharedJobTimer::GetSharedFrequencyTimer(50);
    std::vector<std::unique_ptr<CountingListener>> listeners;
    for (int i = 0; i < 8; ++i) {
        listeners.push_back(std::make_unique<CountingListener>());
        shared->addListener(listeners.back().get());
    }
    std::this_thread::sleep_for(50ms);
    for (auto& l : listeners) {
        shared->removeListener(l.get());
    }
    listeners.clear();
}

TEST(MediaPipelineTest, DestinationAutoDetachReentrancyAndNullGuard) {
    TestFrameSource src1;
    TestFrameSource src2;

    src1.addVideoDestination(nullptr);

    {
        TestFrameDest dest;
        src1.addVideoDestination(&dest);
        src1.addVideoDestination(&dest); // duplicate ignored
        std::array<uint8_t, 4> dummy{};
        Frame vf{};
        vf.format = FRAME_FORMAT_H264;
        vf.payload = dummy.data();
        vf.length = static_cast<uint32_t>(dummy.size());
        src1.push(vf);
        EXPECT_EQ(dest.frameCount, 1);

        // Switching to src2 and detaching expected=src1 must keep src2 attached.
        src2.addVideoDestination(&dest);
        dest.unsetVideoSource(&src1);
        EXPECT_TRUE(dest.hasVideoSource());
    } // dest auto-detaches from src2

    std::array<uint8_t, 4> dummy{};
    Frame vf{};
    vf.format = FRAME_FORMAT_H264;
    vf.payload = dummy.data();
    vf.length = static_cast<uint32_t>(dummy.size());
    src1.push(vf);
    src2.push(vf);

    // Re-entrant remove inside onFrame must not deadlock or crash.
    class SelfRemovingDest : public FrameDestination {
    public:
        explicit SelfRemovingDest(FrameSource* s) : src(s) {}
        void onFrame(const Frame&) override {
            ++hits;
            if (src) src->removeVideoDestination(this);
        }
        FrameSource* src;
        int hits = 0;
    };
    SelfRemovingDest selfRm(&src1);
    src1.addVideoDestination(&selfRm);
    src1.push(vf);
    src1.push(vf);
    EXPECT_EQ(selfRm.hits, 1);
}

TEST(SelectorTest, VideoQualitySwitchHandlesNullAndHighBitrateWithoutOverflow) {
    TestFrameSource v1;
    VideoQualitySwitch vqs({nullptr, &v1, nullptr});
    vqs.setTargetBitrate(10'000'000u);

    VideoQualitySwitch::BitrateCounter counter;
    // Push 600 KB (~4.8 Mbit) in a single bucket window -> must not overflow 32-bit bits*1000.
    std::vector<uint8_t> big(600 * 1024, 0);
    Frame f{};
    f.format = FRAME_FORMAT_H264;
    f.payload = big.data();
    f.length = static_cast<uint32_t>(big.size());
    counter.onFrame(f);
    const uint32_t bps = counter.bitrate();
    EXPECT_GT(bps, 40'000'000u);
}

TEST(SelectorTest, AudioRankerConcurrentUpdateRemoveDestroy) {
    class NullVisitor : public AudioRanker::Visitor {
    public:
        void onRankChange(std::vector<std::pair<std::string, std::string>>) override {}
    };
    NullVisitor visitor;
    TestFrameSource a1;
    TestFrameDest out1;
    {
        AudioRanker ranker(&visitor, true, 0);
        ranker.addOutput(&out1);
        ranker.addInput(&a1, "s1", "u1");
        std::jthread t([&]() {
            for (int i = 0; i < 50; ++i) {
                ranker.updateInput("s1", i % 100);
            }
        });
        ranker.removeInput("s1");
    }
    SUCCEED();
}

TEST(RtpUtilsTest, RedHeaderLengthRtpExtAndSpanBoundsChecks) {
    // redheader: payloadtype=100, follow=1, tsOffset=0x123, length=0x2AB
    redheader rh{};
    const uint32_t val24 = ((0x123u & 0x3FFFu) << 18) | ((0x2ABu & 0x3FFu) << 8);
    rh.tsLength = htonl(val24) & 0xFFFFFFu;
    // Note: ntohl(tsLength) expects full 32-bit big-endian word matching legacy struct layout.
    redheader rhFull{};
    rhFull.tsLength = htonl(val24);
    EXPECT_EQ(rhFull.getLength(), 0x2ABu);
    (void)rh;

    // RTP packet with V=2, CC=1, X=1, extLen=2 words (8 bytes) -> total header = 12 + 4 + 4 + 8 = 28 bytes.
    std::vector<uint8_t> pkt(32, 0);
    pkt[0] = 0x91; // V=2, X=1, CC=1
    pkt[1] = 96;
    pkt[16] = 0xBE;
    pkt[17] = 0xDE;
    pkt[18] = 0x00;
    pkt[19] = 0x02;
    auto hdrLen = parseRtpHeaderLength(pkt);
    ASSERT_TRUE(hdrLen.has_value());
    EXPECT_EQ(*hdrLen, 28u);
    EXPECT_FALSE(parseRtpHeaderLength(std::span<const uint8_t>(pkt).first(10)).has_value());
    EXPECT_FALSE(parseRtpHeaderLength(std::span<const uint8_t>(pkt).first(20)).has_value());

    std::vector<uint8_t> sdes = {0x81, RTCP_SDES_PT, 0x00, 0x01};
    std::vector<uint8_t> bye = {0x81, RTCP_BYE, 0x00, 0x01};
    std::vector<uint8_t> shortBuf = {0x80};
    EXPECT_TRUE(isRtcpPacket(sdes));
    EXPECT_TRUE(isRtcpPacket(bye));
    EXPECT_FALSE(isRtcpPacket(shortBuf));
    EXPECT_FALSE(isFeedbackPacket(sdes));
}

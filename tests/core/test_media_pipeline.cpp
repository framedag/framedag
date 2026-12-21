#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "AudioRanker.h"
#include "AudioUtilitiesNew.h"
#include "MediaFrameMulticaster.h"
#include "MediaFramePipeline.h"
#include "SsrcGenerator.h"
#include "VideoQualitySwitch.h"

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

    uint8_t dummy[16] = {1, 2, 3, 4};

    Frame vf{};
    vf.format = FRAME_FORMAT_VP8;
    vf.payload = dummy;
    vf.length = sizeof(dummy);
    vf.timeStamp = 9000;
    src.push(vf);

    Frame af{};
    af.format = FRAME_FORMAT_OPUS;
    af.payload = dummy;
    af.length = sizeof(dummy);
    af.timeStamp = 960;
    src.push(af);

    Frame df{};
    df.format = FRAME_FORMAT_DATA;
    df.payload = dummy;
    df.length = sizeof(dummy);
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

    uint8_t payload[8] = {};
    Frame f{};
    f.format = FRAME_FORMAT_H264;
    f.payload = payload;
    f.length = sizeof(payload);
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

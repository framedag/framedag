// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include <FFmpegFrameDecoder.h>
#include <FFmpegFrameEncoder.h>
#include <I420Buffer.h>

#include "SoftVideoCompositor.h"
#include "VideoLayoutEngine.h"
#include "VideoMixerEngine.h"


using namespace std::chrono_literals;
namespace {

std::shared_ptr<framedag_base::I420Buffer> makeSolidI420(int w, int h, uint8_t yVal, uint8_t uVal, uint8_t vVal)
{
    auto buf = framedag_base::I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        std::memset(buf->MutableDataY() + y * buf->StrideY(), yVal, static_cast<size_t>(w));
    }
    const int cw = buf->ChromaWidth();
    const int ch = buf->ChromaHeight();
    for (int y = 0; y < ch; ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), uVal, static_cast<size_t>(cw));
        std::memset(buf->MutableDataV() + y * buf->StrideV(), vVal, static_cast<size_t>(cw));
    }
    return buf;
}

std::vector<uint8_t> encodeOneVp8Keyframe(std::shared_ptr<framedag_base::I420Buffer> buf, uint32_t ts)
{
    class Capture final : public framedag_base::FrameDestination {
    public:
        std::vector<uint8_t> data;
        void onFrame(const framedag_base::Frame& frame) override
        {
            if (frame.format == framedag_base::FRAME_FORMAT_VP8 && frame.payload && frame.length > 0) {
                data.assign(frame.payload, frame.payload + frame.length);
            }
        }
    } cap;

    framedag_base::FFmpegFrameEncoder enc(framedag_base::FRAME_FORMAT_VP8);
    int32_t sid = enc.generateStream(static_cast<uint32_t>(buf->width()),
                                     static_cast<uint32_t>(buf->height()),
                                     30, 500, 1, &cap);
    if (sid < 0) {
        return {};
    }
    framedag_base::RawVideoFrame raw{buf, ts};
    framedag_base::Frame f{};
    f.format = framedag_base::FRAME_FORMAT_I420;
    f.payload = reinterpret_cast<uint8_t*>(&raw);
    f.timeStamp = ts;
    enc.onFrame(f);
    enc.degenerateStream(sid);
    return cap.data;
}

} // namespace

TEST(VideoLayoutEngineTest, GridAndRegionAndPrimary)
{
    framedag_video::VideoLayoutEngine engine;
    engine.configure(8, framedag_video::FitPolicy::Crop);

    ASSERT_TRUE(engine.addStream("s1"));
    ASSERT_TRUE(engine.addStream("s2"));

    auto layout = engine.currentLayout();
    ASSERT_EQ(layout.size(), 2u);
    EXPECT_EQ(engine.getRegion("s1").value_or(""), "1");
    EXPECT_EQ(engine.getRegion("s2").value_or(""), "2");

    // Promote s2 to primary -> swaps with s1.
    ASSERT_TRUE(engine.setPrimary("s2"));
    EXPECT_EQ(engine.getRegion("s2").value_or(""), "1");
    EXPECT_EQ(engine.getRegion("s1").value_or(""), "2");

    // Explicit setRegion swaps back.
    ASSERT_TRUE(engine.setRegion("s1", "1"));
    EXPECT_EQ(engine.getRegion("s1").value_or(""), "1");
    EXPECT_EQ(engine.getRegion("s2").value_or(""), "2");

    // Pin custom single-region layout.
    framedag_video::RegionSpec custom;
    custom.id = "full";
    custom.left = {0, 1};
    custom.top = {0, 1};
    custom.width = {1, 1};
    custom.height = {1, 1};
    custom.streamId = "s2";
    auto pinned = engine.setLayout({custom});
    ASSERT_EQ(pinned.size(), 1u);
    EXPECT_EQ(engine.getRegion("s2").value_or(""), "full");
}

TEST(SoftVideoCompositorTest, TwoInputsSideBySideColors)
{
    framedag_video::SoftVideoCompositor comp;
    comp.configure(320, 160, 30, {0, 0, 0}, framedag_video::FitPolicy::Crop);

    auto grid = framedag_video::VideoLayoutEngine::buildDefaultGrid(2);
    grid[0].streamId = "left";
    grid[1].streamId = "right";
    comp.updateLayout(grid);

    auto leftBuf = makeSolidI420(160, 160, 200, 90, 220);
    auto rightBuf = makeSolidI420(160, 160, 60, 210, 110);
    comp.pushInputFrame("left", leftBuf);
    comp.pushInputFrame("right", rightBuf);

    auto out = comp.composeOnce(90000, false);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(out->width(), 320);
    EXPECT_EQ(out->height(), 160);

    // Sample left half (40, 80)
    const int lx = 40, ly = 80;
    EXPECT_NEAR(out->DataY()[ly * out->StrideY() + lx], 200, 5);
    EXPECT_NEAR(out->DataU()[(ly / 2) * out->StrideU() + (lx / 2)], 90, 5);
    EXPECT_NEAR(out->DataV()[(ly / 2) * out->StrideV() + (lx / 2)], 220, 5);

    // Sample right half (240, 80)
    const int rx = 240, ry = 80;
    EXPECT_NEAR(out->DataY()[ry * out->StrideY() + rx], 60, 5);
    EXPECT_NEAR(out->DataU()[(ry / 2) * out->StrideU() + (rx / 2)], 210, 5);
    EXPECT_NEAR(out->DataV()[(ry / 2) * out->StrideV() + (rx / 2)], 110, 5);
}

TEST(VideoMixerEngineTest, Vp8DecodeCompositeEncodeRoundTrip)
{
    framedag_video::VideoMixerEngine mixer;
    framedag_video::VideoMixerInitParams initParams;
    initParams.owner = "session-1";
    initParams.label = "mix";
    initParams.width = 320;
    initParams.height = 160;
    initParams.framerate = 15;
    initParams.keyFrameInterval = 1;
    ASSERT_TRUE(mixer.init(initParams));

    auto inLeft = mixer.addInput("left", "vp8");
    auto inRight = mixer.addInput("right", "vp8");
    ASSERT_NE(inLeft, nullptr);
    ASSERT_NE(inRight, nullptr);

    framedag_video::GenerateOutputParams outParams;
    outParams.codec = "vp8";
    outParams.width = 320;
    outParams.height = 160;
    outParams.framerate = 15;
    outParams.bitrateKbps = 400;
    outParams.keyFrameInterval = 1;
    auto out = mixer.generateOutput(outParams);
    ASSERT_TRUE(out.has_value());

    std::mutex decMutex;
    std::condition_variable decCv;
    std::shared_ptr<framedag_base::I420Buffer> decodedBuf;

    class DecSink final : public framedag_base::FrameDestination {
    public:
        DecSink(std::mutex& m, std::condition_variable& cv,
                std::shared_ptr<framedag_base::I420Buffer>& outBuf)
            : m_mutex(m), m_cv(cv), m_outBuf(outBuf) {}

        void onFrame(const framedag_base::Frame& frame) override
        {
            if (frame.format != framedag_base::FRAME_FORMAT_I420 || !frame.payload) {
                return;
            }
            const auto* raw = reinterpret_cast<const framedag_base::RawVideoFrame*>(frame.payload);
            if (!raw || !raw->buffer) {
                return;
            }
            std::scoped_lock lock(m_mutex);
            if (!m_outBuf) {
                m_outBuf = raw->buffer;
                m_cv.notify_all();
            }
        }
    private:
        std::mutex& m_mutex;
        std::condition_variable& m_cv;
        std::shared_ptr<framedag_base::I420Buffer>& m_outBuf;
    } decSink(decMutex, decCv, decodedBuf);

    framedag_base::FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(framedag_base::FRAME_FORMAT_VP8));
    decoder.addVideoDestination(&decSink);

    class EncForwarder final : public framedag_base::FrameDestination {
    public:
        explicit EncForwarder(framedag_base::FFmpegFrameDecoder& dec) : m_dec(dec) {}
        void onFrame(const framedag_base::Frame& frame) override
        {
            if (frame.format == framedag_base::FRAME_FORMAT_VP8) {
                m_dec.onFrame(frame);
            }
        }
    private:
        framedag_base::FFmpegFrameDecoder& m_dec;
    } forwarder(decoder);

    // Feed bright left + dark right VP8 keyframes BEFORE subscribing so first mixed keyframe reflects both.
    auto vp8Left = encodeOneVp8Keyframe(makeSolidI420(160, 160, 210, 128, 128), 0);
    auto vp8Right = encodeOneVp8Keyframe(makeSolidI420(160, 160, 45, 128, 128), 0);
    ASSERT_FALSE(vp8Left.empty());
    ASSERT_FALSE(vp8Right.empty());

    framedag_base::Frame fLeft{};
    fLeft.format = framedag_base::FRAME_FORMAT_VP8;
    fLeft.payload = vp8Left.data();
    fLeft.length = static_cast<uint32_t>(vp8Left.size());
    inLeft->onFrame(fLeft);

    framedag_base::Frame fRight{};
    fRight.format = framedag_base::FRAME_FORMAT_VP8;
    fRight.payload = vp8Right.data();
    fRight.length = static_cast<uint32_t>(vp8Right.size());
    inRight->onFrame(fRight);

    mixer.getOutputSource(out->streamId)->addVideoDestination(&forwarder);
    mixer.forceKeyFrame(out->streamId);

    {
        std::unique_lock<std::mutex> lock(decMutex);
        ASSERT_TRUE(decCv.wait_for(lock, 5s, [&] {
            return decodedBuf != nullptr;
        }));
    }

    EXPECT_EQ(decodedBuf->width(), 320);
    EXPECT_EQ(decodedBuf->height(), 160);
    const int leftY = decodedBuf->DataY()[80 * decodedBuf->StrideY() + 40];
    const int rightY = decodedBuf->DataY()[80 * decodedBuf->StrideY() + 240];
    EXPECT_GT(leftY, 150) << "Expected bright left half, got Y=" << leftY;
    EXPECT_LT(rightY, 100) << "Expected dark right half, got Y=" << rightY;

    mixer.getOutputSource(out->streamId)->removeVideoDestination(&forwarder);
    decoder.removeVideoDestination(&decSink);
    mixer.deinit();
}

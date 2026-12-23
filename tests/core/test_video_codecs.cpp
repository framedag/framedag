// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include "FFmpegFrameDecoder.h"
#include "FFmpegFrameEncoder.h"
#include "FrameConverter.h"
#include "I420Buffer.h"
#include "I420BufferManager.h"

using namespace owt_base;

namespace {

std::shared_ptr<I420Buffer> makePatternI420(int width, int height, uint8_t seed) {
    auto buf = I420Buffer::Create(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            buf->MutableDataY()[y * buf->StrideY() + x] =
                static_cast<uint8_t>((x + y + seed) & 0xFF);
        }
    }
    const int cw = buf->ChromaWidth();
    const int ch = buf->ChromaHeight();
    for (int y = 0; y < ch; ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), 100, cw);
        std::memset(buf->MutableDataV() + y * buf->StrideV(), 150, cw);
    }
    return buf;
}

class EncodedCollector : public FrameDestination {
public:
    struct EncPacket {
        std::vector<uint8_t> data;
        uint32_t timestamp = 0;
        uint16_t width = 0;
        uint16_t height = 0;
        bool isKeyFrame = false;
    };

    void onFrame(const Frame& frame) override {
        EncPacket pkt;
        pkt.data.assign(frame.payload, frame.payload + frame.length);
        pkt.timestamp = frame.timeStamp;
        pkt.width = frame.additionalInfo.video.width;
        pkt.height = frame.additionalInfo.video.height;
        pkt.isKeyFrame = frame.additionalInfo.video.isKeyFrame;
        packets.push_back(std::move(pkt));
    }

    std::vector<EncPacket> packets;
};

class DecodedCollector : public FrameDestination {
public:
    void onFrame(const Frame& frame) override {
        ASSERT_EQ(frame.format, FRAME_FORMAT_I420);
        const auto* raw = reinterpret_cast<const RawVideoFrame*>(frame.payload);
        ASSERT_NE(raw, nullptr);
        ASSERT_NE(raw->buffer, nullptr);
        ++count;
        lastWidth = raw->width();
        lastHeight = raw->height();
        lastY0 = raw->buffer->DataY()[0];
    }

    int count = 0;
    int lastWidth = 0;
    int lastHeight = 0;
    uint8_t lastY0 = 0;
};

} // namespace

TEST(I420BufferManagerTest, ReuseAndCapacityLimit) {
    I420BufferManager mgr(2);
    auto b1 = mgr.getFreeBuffer(160, 120);
    auto b2 = mgr.getFreeBuffer(160, 120);
    ASSERT_NE(b1, nullptr);
    ASSERT_NE(b2, nullptr);
    EXPECT_EQ(mgr.poolSize(), 2u);
    EXPECT_EQ(mgr.getFreeBuffer(160, 120), nullptr);

    I420Buffer* raw1 = b1.get();
    b1.reset();
    auto b1Reused = mgr.getFreeBuffer(160, 120);
    ASSERT_NE(b1Reused, nullptr);
    EXPECT_EQ(b1Reused.get(), raw1);
}

TEST(FrameConverterTest, CopyAndScale) {
    FrameConverter converter;
    auto src = makePatternI420(320, 240, 20);
    auto same = I420Buffer::Create(320, 240);
    ASSERT_TRUE(converter.convert(src.get(), same.get()));
    EXPECT_EQ(same->DataY()[0], src->DataY()[0]);
    EXPECT_EQ(same->DataY()[120 * same->StrideY() + 160],
              src->DataY()[120 * src->StrideY() + 160]);

    auto scaled = I420Buffer::Create(160, 120);
    ASSERT_TRUE(converter.convert(src.get(), scaled.get()));
    EXPECT_EQ(scaled->width(), 160);
    EXPECT_EQ(scaled->height(), 120);
    EXPECT_GT(scaled->DataY()[60 * scaled->StrideY() + 80], 0);
}

TEST(FFmpegCodecRoundTripTest, Vp8EncodeDecode) {
    ASSERT_TRUE(FFmpegFrameEncoder::supportFormat(FRAME_FORMAT_VP8));
    ASSERT_TRUE(FFmpegFrameDecoder::supportFormat(FRAME_FORMAT_VP8));

    FFmpegFrameEncoder encoder(FRAME_FORMAT_VP8);
    EncodedCollector encOut;
    const int32_t streamId = encoder.generateStream(320, 240, 30, 500, 2, &encOut);
    ASSERT_GT(streamId, 0);
    EXPECT_FALSE(encoder.isIdle());

    for (int i = 0; i < 5; ++i) {
        if (i == 3) {
            encoder.requestKeyFrame(streamId);
        }
        auto buf = makePatternI420(320, 240, static_cast<uint8_t>(i * 15));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 3000)};
        Frame f{};
        f.format = FRAME_FORMAT_I420;
        f.payload = reinterpret_cast<uint8_t*>(&raw);
        f.timeStamp = raw.timestamp;
        f.additionalInfo.video.width = 320;
        f.additionalInfo.video.height = 240;
        encoder.onFrame(f);
    }

    ASSERT_GE(encOut.packets.size(), 1u);
    EXPECT_TRUE(encOut.packets.front().isKeyFrame);
    EXPECT_GT(encOut.packets.front().data.size(), 0u);
    EXPECT_EQ(encOut.packets.front().width, 320);
    EXPECT_EQ(encOut.packets.front().height, 240);

    encoder.setBitrate(800, streamId);

    FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(FRAME_FORMAT_VP8));
    DecodedCollector decOut;
    decoder.addVideoDestination(&decOut);

    for (auto& pkt : encOut.packets) {
        Frame ef{};
        ef.format = FRAME_FORMAT_VP8;
        ef.payload = pkt.data.data();
        ef.length = static_cast<uint32_t>(pkt.data.size());
        ef.timeStamp = pkt.timestamp;
        ef.additionalInfo.video.width = pkt.width;
        ef.additionalInfo.video.height = pkt.height;
        ef.additionalInfo.video.isKeyFrame = pkt.isKeyFrame;
        decoder.onFrame(ef);
    }

    EXPECT_EQ(decOut.count, static_cast<int>(encOut.packets.size()));
    EXPECT_EQ(decOut.lastWidth, 320);
    EXPECT_EQ(decOut.lastHeight, 240);

    encoder.degenerateStream(streamId);
    EXPECT_TRUE(encoder.isIdle());
}

TEST(FFmpegCodecRoundTripTest, ReinitDecoderAndReentrantEncoderCallbacks) {
    class ReentrantDest : public FrameDestination {
    public:
        FFmpegFrameEncoder* enc = nullptr;
        int32_t sid = -1;
        int packets = 0;
        void onFrame(const Frame&) override {
            ++packets;
            if (enc && sid > 0 && packets == 1) {
                enc->requestKeyFrame(sid);
                enc->setBitrate(600, sid);
            }
        }
    };

    FFmpegFrameEncoder encoder(FRAME_FORMAT_VP8);
    ReentrantDest dest;
    dest.enc = &encoder;
    const int32_t sid = encoder.generateStream(160, 120, 30, 400, 2, &dest);
    ASSERT_GT(sid, 0);
    dest.sid = sid;

    for (int i = 0; i < 3; ++i) {
        auto buf = makePatternI420(160, 120, static_cast<uint8_t>(i * 20));
        RawVideoFrame raw{buf, static_cast<uint32_t>(i * 3000)};
        Frame f{};
        f.format = FRAME_FORMAT_I420;
        f.payload = reinterpret_cast<uint8_t*>(&raw);
        f.timeStamp = raw.timestamp;
        f.additionalInfo.video.width = 160;
        f.additionalInfo.video.height = 120;
        encoder.onFrame(f);
    }
    EXPECT_GE(dest.packets, 1);
    encoder.degenerateStream(sid);

    FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(FRAME_FORMAT_VP8));
    ASSERT_TRUE(decoder.init(FRAME_FORMAT_H264)); // must cleanly release prior context
}

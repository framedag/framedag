// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

// Modern FFmpeg 6.1 VideoFrameEncoder replacing legacy WebRTC M59 VCMFrameEncoder.

#ifndef FFmpegFrameEncoder_h
#define FFmpegFrameEncoder_h

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <logger.h>

#include "FFmpegUtils.h"
#include "FrameConverter.h"
#include "I420Buffer.h"
#include "MediaFramePipeline.h"

namespace framedag_base {

enum class HwAccelMode {
    SoftwareOnly,
    Auto,
    Vaapi,
    Nvenc,
};

class FFmpegFrameEncoder final : public VideoFrameEncoder {
    DECLARE_LOGGER();

public:
    explicit FFmpegFrameEncoder(FrameFormat format);
    ~FFmpegFrameEncoder() override;

    FFmpegFrameEncoder(const FFmpegFrameEncoder&) = delete;
    FFmpegFrameEncoder& operator=(const FFmpegFrameEncoder&) = delete;
    FFmpegFrameEncoder(FFmpegFrameEncoder&&) = delete;
    FFmpegFrameEncoder& operator=(FFmpegFrameEncoder&&) = delete;

    [[nodiscard]] static bool supportFormat(FrameFormat format);
    [[nodiscard]] static HwAccelMode detectHwAccelModeFromEnv();

    void setHwAccelMode(HwAccelMode mode);
    [[nodiscard]] HwAccelMode hwAccelMode() const noexcept
    {
        return m_hwMode.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::string activeEncoderName(int32_t streamId);

    // FrameDestination
    void onFrame(const Frame& frame) override;

    // VideoFrameEncoder
    FrameFormat getInputFormat() override { return FRAME_FORMAT_I420; }
    bool canSimulcast(FrameFormat format, uint32_t width, uint32_t height) override;
    bool isIdle() override;
    int32_t generateStream(uint32_t width,
                           uint32_t height,
                           uint32_t frameRate,
                           uint32_t bitrateKbps,
                           uint32_t keyFrameIntervalSeconds,
                           FrameDestination* dest) override;
    void degenerateStream(int32_t streamId) override;
    void setBitrate(unsigned short kbps, int32_t streamId) override;
    void requestKeyFrame(int32_t streamId) override;

private:
    struct EncoderStream {
        int32_t id = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t frameRate = 30;
        std::atomic<uint32_t> bitrateKbps{500};
        std::atomic<uint32_t> pendingBitrateKbps{0};
        uint32_t keyFrameIntervalSeconds = 2;
        int64_t frameIndex = 0;
        std::string encoderName;
        std::atomic<bool> forceKeyFrame{true};
        std::atomic<FrameDestination*> dest{nullptr};
        std::mutex encodeMutex;
        AVCodecContextPtr ctx;
        AVFramePtr avFrame;
        AVPacketPtr pkt;
        std::shared_ptr<I420Buffer> scaledBuffer;
    };

    static const AVCodec* findEncoderForFormat(FrameFormat format);
    static std::vector<const AVCodec*> findEncoderCandidates(FrameFormat format, HwAccelMode mode);
    void encodeStream(EncoderStream& stream, const I420Buffer* src, uint32_t timestamp);

    FrameFormat m_format = FRAME_FORMAT_UNKNOWN;
    std::atomic<HwAccelMode> m_hwMode{HwAccelMode::SoftwareOnly};
    FrameConverter m_converter;
    std::mutex m_mutex;
    int32_t m_nextStreamId = 1;
    std::map<int32_t, std::shared_ptr<EncoderStream>> m_streams;
};

} // namespace framedag_base

#endif /* FFmpegFrameEncoder_h */

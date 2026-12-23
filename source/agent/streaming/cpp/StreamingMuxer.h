// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_STREAMING_MUXER_H_
#define OWT_STREAMING_MUXER_H_

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <MediaFramePipeline.h>
#include <logger.h>

extern "C" {
#include <libavformat/avformat.h>
}

namespace owt_streaming {

class StreamingMuxer final : public owt_base::FrameDestination {
    DECLARE_LOGGER();

public:
    struct Config {
        std::string url;
        std::string format; // "flv", "hls", "mpegts", "mp4", "matroska", "webm" (auto-inferred if empty)
        int hlsTime = 2;
        int hlsListSize = 5;
        bool muxAudio = true;
        bool muxVideo = true;
    };

    explicit StreamingMuxer(Config config);
    ~StreamingMuxer() override;

    StreamingMuxer(const StreamingMuxer&) = delete;
    StreamingMuxer& operator=(const StreamingMuxer&) = delete;
    StreamingMuxer(StreamingMuxer&&) = delete;
    StreamingMuxer& operator=(StreamingMuxer&&) = delete;

    bool start();
    void stop();

    void onFrame(const owt_base::Frame& frame) override;

    [[nodiscard]] bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    [[nodiscard]] uint64_t packetsWritten() const noexcept { return m_packetsWritten.load(std::memory_order_acquire); }
    [[nodiscard]] std::string resolvedFormat() const { return m_resolvedFormat; }

private:
    struct PendingFrame {
        bool isVideo = false;
        owt_base::FrameFormat format = owt_base::FRAME_FORMAT_UNKNOWN;
        std::vector<uint8_t> data;
        uint32_t timestamp = 0;
        uint16_t width = 0;
        uint16_t height = 0;
        bool isKeyFrame = false;
        uint32_t sampleRate = 48000;
        uint16_t channels = 2;
    };

    bool ensureHeaderWrittenLocked();
    void flushPendingLocked();
    bool writePacketLocked(const PendingFrame& pf);

    Config m_config;
    std::string m_resolvedFormat;
    std::atomic<bool> m_running{false};
    std::atomic<uint64_t> m_packetsWritten{0};

    std::mutex m_mutex;
    AVFormatContext* m_fmtCtx = nullptr;
    AVStream* m_videoStream = nullptr;
    AVStream* m_audioStream = nullptr;
    bool m_headerWritten = false;

    bool m_hasVideoSpec = false;
    bool m_seenVideoKeyframe = false;
    owt_base::FrameFormat m_videoFormat = owt_base::FRAME_FORMAT_UNKNOWN;
    uint16_t m_videoWidth = 0;
    uint16_t m_videoHeight = 0;

    bool m_hasAudioSpec = false;
    owt_base::FrameFormat m_audioFormat = owt_base::FRAME_FORMAT_UNKNOWN;
    uint32_t m_audioSampleRate = 48000;
    uint16_t m_audioChannels = 2;

    bool m_hasFirstVideoTs = false;
    uint32_t m_firstVideoTs = 0;
    int64_t m_lastVideoPts = -1;

    bool m_hasFirstAudioTs = false;
    uint32_t m_firstAudioTs = 0;
    int64_t m_lastAudioPts = -1;

    std::vector<PendingFrame> m_pending;
};

} // namespace owt_streaming

#endif // OWT_STREAMING_MUXER_H_

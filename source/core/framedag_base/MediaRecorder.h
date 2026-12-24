// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_BASE_MEDIA_RECORDER_H_
#define FRAMEDAG_BASE_MEDIA_RECORDER_H_

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <logger.h>

#include "MediaFramePipeline.h"

extern "C" {
#include <libavformat/avformat.h>
}

namespace framedag_base {

// Pure C++20 zero-transcode container muxer (MKV / WebM / MP4) built on libavformat.
class MediaRecorder final : public FrameDestination {
    DECLARE_LOGGER();

public:
    struct Config {
        std::string outputPath;
        std::string container; // Optional override: "matroska", "webm", "mp4"; empty = infer
        bool recordVideo = true;
        bool recordAudio = true;
        int hlsSegmentDurationSec = 4;
    };

    explicit MediaRecorder(Config config);
    ~MediaRecorder() override;

    MediaRecorder(const MediaRecorder&) = delete;
    MediaRecorder& operator=(const MediaRecorder&) = delete;

    bool start();
    void stop();
    [[nodiscard]] bool isRecording() const noexcept { return m_recording.load(std::memory_order_acquire); }

    [[nodiscard]] uint64_t videoFramesWritten() const noexcept { return m_videoFramesWritten.load(std::memory_order_acquire); }
    [[nodiscard]] uint64_t audioFramesWritten() const noexcept { return m_audioFramesWritten.load(std::memory_order_acquire); }

    void onFrame(const Frame& frame) override;

private:
    struct PendingFrame {
        bool isVideo = false;
        FrameFormat format = FRAME_FORMAT_UNKNOWN;
        std::vector<uint8_t> data;
        uint32_t timestamp = 0;
        uint16_t width = 0;
        uint16_t height = 0;
        bool isKeyFrame = false;
        uint32_t sampleRate = 0;
        uint32_t channels = 0;
    };

    bool ensureHeaderWrittenLocked();
    bool writePacketLocked(const PendingFrame& pf);
    void flushPendingLocked();

    Config m_config;
    mutable std::mutex m_mutex;
    std::atomic<bool> m_recording{false};
    std::atomic<uint64_t> m_videoFramesWritten{0};
    std::atomic<uint64_t> m_audioFramesWritten{0};

    AVFormatContext* m_fmtCtx = nullptr;
    AVStream* m_videoStream = nullptr;
    AVStream* m_audioStream = nullptr;
    bool m_headerWritten = false;

    bool m_hasVideoSpec = false;
    FrameFormat m_videoFormat = FRAME_FORMAT_UNKNOWN;
    uint16_t m_videoWidth = 640;
    uint16_t m_videoHeight = 480;
    bool m_hasFirstVideoTs = false;
    uint32_t m_firstVideoTs = 0;
    int64_t m_lastVideoPts = -1;

    bool m_hasAudioSpec = false;
    FrameFormat m_audioFormat = FRAME_FORMAT_UNKNOWN;
    uint32_t m_audioSampleRate = 48000;
    uint32_t m_audioChannels = 2;
    bool m_hasFirstAudioTs = false;
    uint32_t m_firstAudioTs = 0;
    int64_t m_lastAudioPts = -1;

    std::vector<PendingFrame> m_pending;
};

} // namespace framedag_base

#endif // FRAMEDAG_BASE_MEDIA_RECORDER_H_

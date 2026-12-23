// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_STREAMING_DEMUXER_H_
#define FRAMEDAG_STREAMING_DEMUXER_H_

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

#include <MediaFramePipeline.h>
#include <logger.h>

extern "C" {
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
}

namespace framedag_streaming {

class StreamingDemuxer final : public framedag_base::FrameSource {
    DECLARE_LOGGER();

public:
    struct Config {
        std::string url;
        std::string transportProtocol; // e.g., "tcp", "udp" for RTSP
        bool enableAudio = true;
        bool enableVideo = true;
    };

    explicit StreamingDemuxer(Config config);
    ~StreamingDemuxer() override;

    StreamingDemuxer(const StreamingDemuxer&) = delete;
    StreamingDemuxer& operator=(const StreamingDemuxer&) = delete;
    StreamingDemuxer(StreamingDemuxer&&) = delete;
    StreamingDemuxer& operator=(StreamingDemuxer&&) = delete;

    bool start();
    void stop();

    [[nodiscard]] bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    [[nodiscard]] bool hasAudio() const noexcept { return m_audioStreamIdx >= 0; }
    [[nodiscard]] bool hasVideo() const noexcept { return m_videoStreamIdx >= 0; }
    [[nodiscard]] std::string audioCodec() const { return m_audioCodecName; }
    [[nodiscard]] std::string videoCodec() const { return m_videoCodecName; }
    [[nodiscard]] int width() const noexcept { return m_width; }
    [[nodiscard]] int height() const noexcept { return m_height; }
    [[nodiscard]] uint64_t packetsRead() const noexcept { return m_packetsRead.load(std::memory_order_acquire); }

private:
    void demuxLoop();
    void emitVideoPacket(AVPacket* pkt, AVStream* st);
    void emitAudioPacket(AVPacket* pkt, AVStream* st);
    void cleanup();

    Config m_config;
    AVFormatContext* m_fmtCtx = nullptr;
    AVBSFContext* m_videoBsf = nullptr;
    std::vector<uint8_t> m_videoExtradata;
    bool m_seenVideoKeyframe = false;
    int m_videoStreamIdx = -1;
    int m_audioStreamIdx = -1;
    framedag_base::FrameFormat m_videoFormat = framedag_base::FRAME_FORMAT_UNKNOWN;
    framedag_base::FrameFormat m_audioFormat = framedag_base::FRAME_FORMAT_UNKNOWN;
    std::string m_videoCodecName;
    std::string m_audioCodecName;
    int m_width = 0;
    int m_height = 0;
    int m_sampleRate = 48000;
    int m_channels = 2;

    std::atomic<bool> m_running{false};
    std::atomic<uint64_t> m_packetsRead{0};
    std::jthread m_thread;
};

} // namespace framedag_streaming

#endif // FRAMEDAG_STREAMING_DEMUXER_H_

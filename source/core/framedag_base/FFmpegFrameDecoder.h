// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FFmpegFrameDecoder_h
#define FFmpegFrameDecoder_h

#include <memory>
#include <mutex>

#include <logger.h>

#include "FFmpegUtils.h"
#include "I420Buffer.h"
#include "I420BufferManager.h"
#include "MediaFramePipeline.h"

namespace framedag_base {

class FFmpegFrameDecoder final : public VideoFrameDecoder {
    DECLARE_LOGGER();

public:
    FFmpegFrameDecoder() = default;
    ~FFmpegFrameDecoder() override = default;

    FFmpegFrameDecoder(const FFmpegFrameDecoder&) = delete;
    FFmpegFrameDecoder& operator=(const FFmpegFrameDecoder&) = delete;
    FFmpegFrameDecoder(FFmpegFrameDecoder&&) = delete;
    FFmpegFrameDecoder& operator=(FFmpegFrameDecoder&&) = delete;

    [[nodiscard]] static bool supportFormat(FrameFormat format);

    void onFrame(const Frame& frame) override;
    bool init(FrameFormat format) override;

private:
    void resetLocked();

    std::mutex m_mutex;
    AVCodecContextPtr m_decCtx;
    AVFramePtr m_decFrame;
    AVPacketPtr m_packet;
    SwsContextPtr m_swsCtx;
    int m_swsSrcWidth = 0;
    int m_swsSrcHeight = 0;
    AVPixelFormat m_swsSrcFmt = AV_PIX_FMT_NONE;

    std::unique_ptr<I420BufferManager> m_bufferManager;
};

} // namespace framedag_base

#endif /* FFmpegFrameDecoder_h */

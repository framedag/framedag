// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FFmpegFrameDecoder_h
#define FFmpegFrameDecoder_h

#include <memory>

#include <logger.h>

#include "I420Buffer.h"
#include "I420BufferManager.h"
#include "MediaFramePipeline.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

namespace owt_base {

class FFmpegFrameDecoder : public VideoFrameDecoder {
    DECLARE_LOGGER();

public:
    FFmpegFrameDecoder();
    ~FFmpegFrameDecoder() override;

    static bool supportFormat(FrameFormat format);

    void onFrame(const Frame& frame) override;
    bool init(FrameFormat format) override;

private:
    char* ff_err2str(int errRet);

    AVCodecContext* m_decCtx = nullptr;
    AVFrame* m_decFrame = nullptr;
    AVPacket* m_packet = nullptr;
    SwsContext* m_swsCtx = nullptr;
    int m_swsSrcWidth = 0;
    int m_swsSrcHeight = 0;
    AVPixelFormat m_swsSrcFmt = AV_PIX_FMT_NONE;

    std::unique_ptr<I420BufferManager> m_bufferManager;
    char m_errbuff[500] = {};
};

} /* namespace owt_base */

#endif /* FFmpegFrameDecoder_h */

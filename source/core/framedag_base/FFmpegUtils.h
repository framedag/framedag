// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <array>
#include <memory>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

namespace framedag_base {

struct AVCodecContextDeleter {
    void operator()(AVCodecContext* ctx) const noexcept
    {
        if (ctx) {
            avcodec_free_context(&ctx);
        }
    }
};

struct AVFrameDeleter {
    void operator()(AVFrame* frame) const noexcept
    {
        if (frame) {
            av_frame_free(&frame);
        }
    }
};

struct AVPacketDeleter {
    void operator()(AVPacket* pkt) const noexcept
    {
        if (pkt) {
            av_packet_free(&pkt);
        }
    }
};

struct SwsContextDeleter {
    void operator()(SwsContext* ctx) const noexcept
    {
        if (ctx) {
            sws_freeContext(ctx);
        }
    }
};

class AVDictionaryHandle final {
public:
    AVDictionaryHandle() = default;
    ~AVDictionaryHandle() { av_dict_free(&m_dict); }

    AVDictionaryHandle(const AVDictionaryHandle&) = delete;
    AVDictionaryHandle& operator=(const AVDictionaryHandle&) = delete;

    [[nodiscard]] AVDictionary** out() noexcept { return &m_dict; }
    [[nodiscard]] AVDictionary* get() const noexcept { return m_dict; }
    void reset() noexcept { av_dict_free(&m_dict); }

private:
    AVDictionary* m_dict = nullptr;
};

using AVCodecContextPtr = std::unique_ptr<AVCodecContext, AVCodecContextDeleter>;
using AVFramePtr = std::unique_ptr<AVFrame, AVFrameDeleter>;
using AVPacketPtr = std::unique_ptr<AVPacket, AVPacketDeleter>;
using SwsContextPtr = std::unique_ptr<SwsContext, SwsContextDeleter>;

[[nodiscard]] inline std::string ffmpegErrorString(int errNum)
{
    std::array<char, AV_ERROR_MAX_STRING_SIZE> errBuf{};
    av_strerror(errNum, errBuf.data(), errBuf.size());
    return std::string(errBuf.data());
}

} // namespace framedag_base

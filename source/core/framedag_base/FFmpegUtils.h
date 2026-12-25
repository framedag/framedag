// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <array>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>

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

// True when the linked FFmpeg was configured with --enable-gpl. GPL builds are
// acceptable for local development, but distributed binaries should link an
// LGPL-only build (see THIRD_PARTY_NOTICES.md).
[[nodiscard]] inline bool ffmpegBuildHasGpl()
{
    const char* cfg = avcodec_configuration();
    return cfg && std::string_view(cfg).find("--enable-gpl") != std::string_view::npos;
}

// GPL-licensed FFmpeg encoders (libx264/libx265) are disabled by default so
// that an accidental system FFmpeg link does not silently create GPL
// obligations for redistributed binaries. Opt in per build with
// -DFRAMEDAG_ENABLE_GPL_ENCODERS=ON or at runtime with
// FRAMEDAG_ALLOW_GPL_ENCODERS=1 when GPL obligations are understood/accepted.
[[nodiscard]] inline bool gplEncodersAllowed()
{
#if defined(FRAMEDAG_ALLOW_GPL_ENCODERS_DEFAULT) && FRAMEDAG_ALLOW_GPL_ENCODERS_DEFAULT
    return true;
#else
    const char* env = std::getenv("FRAMEDAG_ALLOW_GPL_ENCODERS");
    if (!env || !*env) {
        return false;
    }
    const std::string_view v(env);
    return v == "1" || v == "true" || v == "TRUE" || v == "yes" || v == "YES" ||
           v == "on" || v == "ON";
#endif
}

} // namespace framedag_base

// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef AudioUtilities_h
#define AudioUtilities_h

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "MediaFramePipeline.h"

namespace framedag_base {

[[nodiscard]] inline int64_t currentTimeMs() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

[[nodiscard]] inline int64_t steadyTimeMs() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

struct CodecInst {
    int pltype = 0;
    char plname[32]{};
    int plfreq = 0;
    int pacsize = 0;
    size_t channels = 0;
    int rate = 0; // bits/sec
};

[[nodiscard]] std::optional<CodecInst> findAudioCodecInst(FrameFormat format) noexcept;
[[nodiscard]] FrameFormat getAudioFrameFormat(int pltype) noexcept;
bool getAudioCodecInst(FrameFormat format, CodecInst& audioCodec) noexcept;
[[nodiscard]] int getAudioPltype(FrameFormat format) noexcept;
[[nodiscard]] int32_t getAudioSampleRate(FrameFormat format) noexcept;
[[nodiscard]] uint32_t getAudioChannels(FrameFormat format) noexcept;

} // namespace framedag_base

#endif /* AudioUtilities_h */

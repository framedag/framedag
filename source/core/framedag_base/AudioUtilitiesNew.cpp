// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "AudioUtilitiesNew.h"

#include <array>
#include <ranges>

#include "rtputils.h"

namespace framedag_base {

namespace {

struct AudioCodecInsMap {
    FrameFormat format;
    CodecInst codec;
};

constexpr std::array<AudioCodecInsMap, 9> kCodecInsDB{{
    {FRAME_FORMAT_PCMU,         {PCMU_8000_PT,    "PCMU", 8000,  160, 1, 64000}},
    {FRAME_FORMAT_PCMA,         {PCMA_8000_PT,    "PCMA", 8000,  160, 1, 64000}},
    {FRAME_FORMAT_ISAC16,       {ISAC_16000_PT,   "ISAC", 16000, 480, 1, 32000}},
    {FRAME_FORMAT_ISAC32,       {ISAC_32000_PT,   "ISAC", 32000, 960, 1, 56000}},
    {FRAME_FORMAT_OPUS,         {OPUS_48000_PT,   "opus", 48000, 960, 2, 64000}},
    {FRAME_FORMAT_PCM_48000_2,  {L16_48000_PT,    "L16",  48000, 480, 2, 768000}},
    {FRAME_FORMAT_ILBC,         {ILBC_8000_PT,    "ILBC", 8000,  240, 1, 13300}},
    {FRAME_FORMAT_G722_16000_1, {G722_16000_1_PT, "G722", 16000, 320, 1, 64000}},
    {FRAME_FORMAT_G722_16000_2, {G722_16000_2_PT, "G722", 16000, 320, 2, 64000}},
}};

} // namespace

std::optional<CodecInst> findAudioCodecInst(FrameFormat format) noexcept
{
    const auto it = std::ranges::find_if(kCodecInsDB, [format](const auto& entry) {
        return entry.format == format;
    });
    if (it != kCodecInsDB.end()) {
        return it->codec;
    }
    return std::nullopt;
}

bool getAudioCodecInst(FrameFormat format, CodecInst& audioCodec) noexcept
{
    if (auto found = findAudioCodecInst(format)) {
        audioCodec = *found;
        return true;
    }
    return false;
}

int getAudioPltype(FrameFormat format) noexcept
{
    if (auto found = findAudioCodecInst(format)) {
        return found->pltype;
    }
    return INVALID_PT;
}

FrameFormat getAudioFrameFormat(int pltype) noexcept
{
    const auto it = std::ranges::find_if(kCodecInsDB, [pltype](const auto& entry) {
        return entry.codec.pltype == pltype;
    });
    return it != kCodecInsDB.end() ? it->format : FRAME_FORMAT_UNKNOWN;
}

int32_t getAudioSampleRate(FrameFormat format) noexcept
{
    switch (format) {
        case FRAME_FORMAT_AAC_48000_2:
            return 48000;
        case FRAME_FORMAT_AAC:
        case FRAME_FORMAT_AC3:
        case FRAME_FORMAT_NELLYMOSER:
            return 0;
        default:
            break;
    }
    if (auto found = findAudioCodecInst(format)) {
        return found->plfreq;
    }
    return 0;
}

uint32_t getAudioChannels(FrameFormat format) noexcept
{
    switch (format) {
        case FRAME_FORMAT_AAC_48000_2:
            return 2;
        case FRAME_FORMAT_AAC:
        case FRAME_FORMAT_AC3:
        case FRAME_FORMAT_NELLYMOSER:
            return 0;
        default:
            break;
    }
    if (auto found = findAudioCodecInst(format)) {
        return static_cast<uint32_t>(found->channels);
    }
    return 0;
}

} // namespace framedag_base

// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

// Pure POD / ABI-stable media frame definitions shared safely across the
// libc++ (libframedag_rtc_adapter.so) <-> libstdc++ (framedag_base/services) ABI boundary.
// Do NOT include external framework, std::string, or STL container headers here.

#ifndef MediaFrameDefs_h
#define MediaFrameDefs_h

#include <cstddef>
#include <cstdint>

namespace framedag_base {

enum FrameFormat {
    FRAME_FORMAT_UNKNOWN    = 0,

    FRAME_FORMAT_I420       = 100,

    FRAME_FORMAT_VP8        = 200,
    FRAME_FORMAT_VP9,
    FRAME_FORMAT_H264,
    FRAME_FORMAT_H265,
    FRAME_FORMAT_AV1,

    FRAME_FORMAT_MSDK       = 300,

    FRAME_FORMAT_PCM_48000_2    = 800,

    FRAME_FORMAT_PCMU       = 900,
    FRAME_FORMAT_PCMA,
    FRAME_FORMAT_OPUS,
    FRAME_FORMAT_ISAC16,
    FRAME_FORMAT_ISAC32,
    FRAME_FORMAT_ILBC,
    FRAME_FORMAT_G722_16000_1,
    FRAME_FORMAT_G722_16000_2,

    FRAME_FORMAT_AAC,           // ignore sample rate and channels for decoder, default is 48000_2
    FRAME_FORMAT_AAC_48000_2,   // specify sample rate and channels for encoder

    FRAME_FORMAT_AC3,
    FRAME_FORMAT_NELLYMOSER,

    FRAME_FORMAT_DATA,  // Generic data frame.
    FRAME_FORMAT_RTP,   // RTP packet.
};

enum VideoCodecProfile {
    PROFILE_UNKNOWN                     = 0,

    /* AVC Profiles */
    PROFILE_AVC_CONSTRAINED_BASELINE    = 66 + (0x100 << 1),
    PROFILE_AVC_BASELINE                = 66,
    PROFILE_AVC_MAIN                    = 77,
    PROFILE_AVC_HIGH                    = 100,
};

struct VideoFrameSpecificInfo {
    uint16_t width = 0;
    uint16_t height = 0;
    bool isKeyFrame = false;
};

struct AudioFrameSpecificInfo {
    uint8_t isRtpPacket = 0;
    uint32_t nbSamples = 0;
    uint32_t sampleRate = 0;
    uint8_t channels = 0;
    uint8_t voice = 0;
    uint8_t audioLevel = 0;
};

union MediaSpecInfo {
    VideoFrameSpecificInfo video;
    AudioFrameSpecificInfo audio;
};

struct Frame {
    FrameFormat     format = FRAME_FORMAT_UNKNOWN;
    uint8_t*        payload = nullptr;
    uint32_t        length = 0;
    uint32_t        timeStamp = 0;
    MediaSpecInfo   additionalInfo{};
};

enum MetaDataType {
    META_DATA_OWNER_ID = 0,
};

struct MetaData {
    MetaDataType type = META_DATA_OWNER_ID;
    uint8_t* payload = nullptr;
    uint32_t length = 0;
};

[[nodiscard]] constexpr const char* getFormatStr(FrameFormat format) noexcept
{
    switch (format) {
        case FRAME_FORMAT_UNKNOWN:       return "UNKNOWN";
        case FRAME_FORMAT_I420:          return "I420";
        case FRAME_FORMAT_MSDK:          return "MSDK";
        case FRAME_FORMAT_VP8:           return "VP8";
        case FRAME_FORMAT_VP9:           return "VP9";
        case FRAME_FORMAT_H264:          return "H264";
        case FRAME_FORMAT_H265:          return "H265";
        case FRAME_FORMAT_AV1:           return "AV1X";
        case FRAME_FORMAT_PCM_48000_2:   return "PCM_48000_2";
        case FRAME_FORMAT_PCMU:          return "PCMU";
        case FRAME_FORMAT_PCMA:          return "PCMA";
        case FRAME_FORMAT_OPUS:          return "OPUS";
        case FRAME_FORMAT_ISAC16:        return "ISAC16";
        case FRAME_FORMAT_ISAC32:        return "ISAC32";
        case FRAME_FORMAT_ILBC:          return "ILBC";
        case FRAME_FORMAT_G722_16000_1:  return "G722_16000_1";
        case FRAME_FORMAT_G722_16000_2:  return "G722_16000_2";
        case FRAME_FORMAT_AAC:           return "AAC";
        case FRAME_FORMAT_AAC_48000_2:   return "AAC_48000_2";
        case FRAME_FORMAT_AC3:           return "AC3";
        case FRAME_FORMAT_NELLYMOSER:    return "NELLYMOSER";
        case FRAME_FORMAT_DATA:          return "DATA";
        case FRAME_FORMAT_RTP:           return "RTP";
    }
    return "INVALID";
}

[[nodiscard]] constexpr bool isAudioFrame(const Frame& frame) noexcept
{
    return frame.format == FRAME_FORMAT_PCM_48000_2
        || frame.format == FRAME_FORMAT_PCMU
        || frame.format == FRAME_FORMAT_PCMA
        || frame.format == FRAME_FORMAT_OPUS
        || frame.format == FRAME_FORMAT_ISAC16
        || frame.format == FRAME_FORMAT_ISAC32
        || frame.format == FRAME_FORMAT_ILBC
        || frame.format == FRAME_FORMAT_G722_16000_1
        || frame.format == FRAME_FORMAT_G722_16000_2
        || frame.format == FRAME_FORMAT_AAC
        || frame.format == FRAME_FORMAT_AAC_48000_2
        || frame.format == FRAME_FORMAT_AC3
        || frame.format == FRAME_FORMAT_NELLYMOSER;
}

[[nodiscard]] constexpr bool isVideoFrame(const Frame& frame) noexcept
{
    return frame.format == FRAME_FORMAT_I420
        || frame.format == FRAME_FORMAT_MSDK
        || frame.format == FRAME_FORMAT_VP8
        || frame.format == FRAME_FORMAT_VP9
        || frame.format == FRAME_FORMAT_H264
        || frame.format == FRAME_FORMAT_H265
        || frame.format == FRAME_FORMAT_AV1;
}

[[nodiscard]] constexpr bool isDataFrame(const Frame& frame) noexcept
{
    return frame.format == FRAME_FORMAT_DATA || frame.format == FRAME_FORMAT_RTP;
}

enum FeedbackType {
    VIDEO_FEEDBACK,
    AUDIO_FEEDBACK,
    DATA_FEEDBACK
};

enum FeedbackCmd {
    REQUEST_KEY_FRAME,
    SET_BITRATE,
    REQUEST_OWNER_ID,
    INIT_STREAM_ID,
    RTCP_PACKET
};

struct FeedbackMsg {
    static constexpr size_t kMaxBufferByteLength = 128;
    FeedbackType type = VIDEO_FEEDBACK;
    FeedbackCmd  cmd = REQUEST_KEY_FRAME;
    union {
        unsigned short kbps;
        struct RtcpPacket {
            uint32_t len;
            char     buf[kMaxBufferByteLength];
        } rtcp;
    } data{};
    struct MsgBuffer {
        uint32_t len;
        char     data[kMaxBufferByteLength];
    } buffer{};

    constexpr FeedbackMsg() noexcept = default;
    constexpr FeedbackMsg(FeedbackType t, FeedbackCmd c) noexcept
        : type(t), cmd(c) {}
};

} // namespace framedag_base

#endif /* MediaFrameDefs_h */

// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

// Pure POD / C-compatible media frame definitions shared safely across the
// libc++ (libowt_rtc_adapter.so) <-> libstdc++ (owt_base/services) ABI boundary.
// Do NOT include Boost, std::string, or STL container headers here.

#ifndef MediaFrameDefs_h
#define MediaFrameDefs_h

#include <cstdint>

namespace owt_base {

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

    FRAME_FORMAT_DATA,  // Generic data frame. We don't know its detailed structure.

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
    uint16_t width;
    uint16_t height;
    bool isKeyFrame;
};

struct AudioFrameSpecificInfo {
    uint8_t isRtpPacket;
    uint32_t nbSamples;
    uint32_t sampleRate;
    uint8_t channels;
    uint8_t voice;
    uint8_t audioLevel;
};

typedef union MediaSpecInfo {
    VideoFrameSpecificInfo video;
    AudioFrameSpecificInfo audio;
} MediaSpecInfo;

struct Frame {
    FrameFormat     format;
    uint8_t*        payload;
    uint32_t        length;
    uint32_t        timeStamp;
    MediaSpecInfo   additionalInfo;
};

enum MetaDataType {
    META_DATA_OWNER_ID = 0,
};

struct MetaData {
    MetaDataType type;
    uint8_t* payload;
    uint32_t length;
};

inline const char* getFormatStr(const FrameFormat& format) {
    switch (format) {
        case FRAME_FORMAT_UNKNOWN:
            return "UNKNOWN";
        case FRAME_FORMAT_I420:
            return "I420";
        case FRAME_FORMAT_MSDK:
            return "MSDK";
        case FRAME_FORMAT_VP8:
            return "VP8";
        case FRAME_FORMAT_VP9:
            return "VP9";
        case FRAME_FORMAT_H264:
            return "H264";
        case FRAME_FORMAT_H265:
            return "H265";
        case FRAME_FORMAT_AV1:
            return "AV1X";
        case FRAME_FORMAT_PCM_48000_2:
            return "PCM_48000_2";
        case FRAME_FORMAT_PCMU:
            return "PCMU";
        case FRAME_FORMAT_PCMA:
            return "PCMA";
        case FRAME_FORMAT_OPUS:
            return "OPUS";
        case FRAME_FORMAT_ISAC16:
            return "ISAC16";
        case FRAME_FORMAT_ISAC32:
            return "ISAC32";
        case FRAME_FORMAT_ILBC:
            return "ILBC";
        case FRAME_FORMAT_G722_16000_1:
            return "G722_16000_1";
        case FRAME_FORMAT_G722_16000_2:
            return "G722_16000_2";
        case FRAME_FORMAT_AAC:
            return "AAC";
        case FRAME_FORMAT_AAC_48000_2:
            return "AAC_48000_2";
        case FRAME_FORMAT_AC3:
            return "AC3";
        case FRAME_FORMAT_NELLYMOSER:
            return "NELLYMOSER";
        default:
            return "INVALID";
    }
}

inline bool isAudioFrame(const Frame& frame) {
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

inline bool isVideoFrame(const Frame& frame) {
    return frame.format == FRAME_FORMAT_I420
        || frame.format == FRAME_FORMAT_MSDK
        || frame.format == FRAME_FORMAT_VP8
        || frame.format == FRAME_FORMAT_VP9
        || frame.format == FRAME_FORMAT_H264
        || frame.format == FRAME_FORMAT_H265
        || frame.format == FRAME_FORMAT_AV1;
}

inline bool isDataFrame(const Frame& frame) {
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
    static const int kMaxBufferByteLength = 128;
    FeedbackType type;
    FeedbackCmd  cmd;
    union {
        unsigned short kbps;
        struct RtcpPacket {
            uint32_t len;
            char     buf[kMaxBufferByteLength];
        } rtcp;
    } data;
    struct MsgBuffer {
        uint32_t len;
        char     data[kMaxBufferByteLength];
    } buffer;
    FeedbackMsg(FeedbackType t, FeedbackCmd c) : type{t}, cmd{c}, data{}, buffer{} {}
};

} // namespace owt_base

#endif /* MediaFrameDefs_h */

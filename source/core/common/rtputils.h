// Copyright (C) <2012> Pedro Rodriguez (erizo / original OWT-Server contributor)
// Copyright (C) <2019> Intel Corporation
// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0
//
// Derived from Open WebRTC Toolkit (owt-server) legacy RTP helpers; see NOTICE.

/*
 * rtputils.h
 */

#ifndef RTPUTILS_H_
#define RTPUTILS_H_

#include <cstddef>
#include <cstdint>
#include <netinet/in.h>
#include <optional>
#include <span>

#include "rtp/Rtcp.h"
#include "rtp/RtpHeader.h"
#include "rtp/RtpHeaderExt.h"

// RFC 2198 RTP Payload for Redundant Audio Data header block.
struct redheader {
    uint32_t payloadtype : 7;
    uint32_t follow : 1;
    uint32_t tsLength : 24;

    [[nodiscard]] uint32_t getTS() const noexcept
    {
        return (ntohl(tsLength) & 0xfffc0000u) >> 18;
    }

    [[nodiscard]] uint32_t getLength() const noexcept
    {
        // Bits [17:8] in big-endian 24-bit word hold the 10-bit block length.
        return (ntohl(tsLength) & 0x3ff00u) >> 8;
    }
};

// RTCP Payload types
inline constexpr uint8_t RTCP_Sender_PT       = 200; // RTCP Sender Report
inline constexpr uint8_t RTCP_Receiver_PT     = 201; // RTCP Receiver Report
inline constexpr uint8_t RTCP_SDES_PT         = 202;
inline constexpr uint8_t RTCP_BYE             = 203;
inline constexpr uint8_t RTCP_APP             = 204;
inline constexpr uint8_t RTCP_RTP_Feedback_PT = 205; // RTCP Transport Layer Feedback Packet
inline constexpr uint8_t RTCP_PS_Feedback_PT  = 206; // RTCP Payload Specific Feedback Packet

inline constexpr uint8_t RTCP_PLI_FMT = 1;
inline constexpr uint8_t RTCP_SLI_FMT = 2;
inline constexpr uint8_t RTCP_FIR_FMT = 4;
inline constexpr uint8_t RTCP_AFB     = 15;

// RTP Payload types
inline constexpr int VP8_90000_PT    = 100;
inline constexpr int VP9_90000_PT    = 101;
inline constexpr int H264_90000_PT   = 127;
inline constexpr int H265_90000_PT   = 121;
inline constexpr int AV1_90000_PT    = 35;
inline constexpr int RED_90000_PT    = 116;
inline constexpr int ULP_90000_PT    = 117;
inline constexpr int ISAC_16000_PT   = 103;
inline constexpr int ISAC_32000_PT   = 104;
inline constexpr int PCMU_8000_PT    = 0;
inline constexpr int OPUS_48000_PT   = 120;
inline constexpr int PCMA_8000_PT    = 8;
inline constexpr int CN_8000_PT      = 13;
inline constexpr int CN_16000_PT     = 105;
inline constexpr int CN_32000_PT     = 106;
inline constexpr int CN_48000_PT     = 107;
inline constexpr int TEL_8000_PT     = 126;
inline constexpr int ILBC_8000_PT    = 102;
inline constexpr int G722_16000_1_PT = 9;
inline constexpr int G722_16000_2_PT = 119;
inline constexpr int L16_48000_PT    = 83;
inline constexpr int INVALID_PT      = -1;

inline constexpr bool ENABLE_RTP_TRANSMISSION_TIME_OFFSET_EXTENSION = false;
inline constexpr bool ENABLE_RTP_ABS_SEND_TIME_EXTENSION = false;

[[nodiscard]] inline bool isFeedbackPacket(std::span<const uint8_t> pkt) noexcept
{
    if (pkt.size() < 2) {
        return false;
    }
    const uint8_t packetType = pkt[1];
    return packetType == RTCP_Receiver_PT ||
           packetType == RTCP_PS_Feedback_PT ||
           packetType == RTCP_RTP_Feedback_PT;
}

[[nodiscard]] inline bool isRtcpPacket(std::span<const uint8_t> pkt) noexcept
{
    if (pkt.size() < 2) {
        return false;
    }
    const uint8_t packetType = pkt[1];
    return packetType >= RTCP_Sender_PT && packetType <= RTCP_PS_Feedback_PT;
}

[[nodiscard]] inline std::optional<size_t> parseRtpHeaderLength(std::span<const uint8_t> pkt) noexcept
{
    if (pkt.size() < RTPHeader::MIN_SIZE) {
        return std::nullopt;
    }
    const uint8_t version = (pkt[0] >> 6) & 0x03u;
    if (version != 2) {
        return std::nullopt;
    }
    const size_t csrcCount = pkt[0] & 0x0Fu;
    const bool hasExtension = (pkt[0] & 0x10u) != 0;
    size_t offset = static_cast<size_t>(RTPHeader::MIN_SIZE) + csrcCount * 4u;
    if (offset > pkt.size()) {
        return std::nullopt;
    }
    if (hasExtension) {
        if (offset + 4u > pkt.size()) {
            return std::nullopt;
        }
        const uint16_t extLenWords = static_cast<uint16_t>(
            (static_cast<uint16_t>(pkt[offset + 2u]) << 8) | pkt[offset + 3u]);
        offset += 4u + static_cast<size_t>(extLenWords) * 4u;
        if (offset > pkt.size()) {
            return std::nullopt;
        }
    }
    return offset;
}

[[nodiscard]] inline bool isFeedback(const char* buf) noexcept
{
    if (!buf) {
        return false;
    }
    return isFeedbackPacket(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(buf), 2));
}

[[nodiscard]] inline bool isRTCP(const char* buf) noexcept
{
    if (!buf) {
        return false;
    }
    return isRtcpPacket(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(buf), 2));
}

#endif /* RTPUTILS_H_ */

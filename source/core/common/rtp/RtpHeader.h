// Copyright (C) <2012> Pedro Rodriguez (erizo / original OWT-Server contributor)
// Copyright (C) <2019> Intel Corporation
// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0
//
// Derived from Open WebRTC Toolkit (owt-server) legacy RTP helpers; see NOTICE.

/*
 * RtpHeader.h
 */

#ifndef RTPHEADER_H_
#define RTPHEADER_H_

#include <cstdint>
#include <netinet/in.h>

class RTPHeader {
public:
    static constexpr int MIN_SIZE = 12;
    static constexpr int RTP_ONE_BYTE_HEADER_EXTENSION = 0xBEDE;

    constexpr RTPHeader() noexcept
        : cc_(0)
        , extension_(0)
        , padding_(0)
        , version_(2)
        , payloadType_(0)
        , marker_(0)
        , seqNumber_(0)
        , timestamp_(0)
        , ssrc_(0)
        , extId_(0)
        , extLength_(0)
    {
    }

    [[nodiscard]] uint8_t getMarker() const noexcept { return marker_; }
    void setMarker(uint8_t marker) noexcept { marker_ = marker; }

    [[nodiscard]] uint8_t getExtension() const noexcept { return extension_; }
    void setExtension(uint8_t ext) noexcept { extension_ = ext; }

    [[nodiscard]] uint8_t hasPadding() const noexcept { return padding_; }

    [[nodiscard]] uint8_t getVersion() const noexcept { return version_; }
    void setVersion(uint8_t ver) noexcept { version_ = ver; }

    [[nodiscard]] uint8_t getPayloadType() const noexcept { return payloadType_; }
    void setPayloadType(uint8_t payloadType) noexcept { payloadType_ = payloadType; }

    [[nodiscard]] uint16_t getSeqNumber() const noexcept { return ntohs(seqNumber_); }
    void setSeqNumber(uint16_t seqNumber) noexcept { seqNumber_ = htons(seqNumber); }

    [[nodiscard]] uint32_t getTimestamp() const noexcept { return ntohl(timestamp_); }
    void setTimestamp(uint32_t timestamp) noexcept { timestamp_ = htonl(timestamp); }

    [[nodiscard]] uint32_t getSSRC() const noexcept { return ntohl(ssrc_); }
    void setSSRC(uint32_t ssrc) noexcept { ssrc_ = htonl(ssrc); }

    [[nodiscard]] uint16_t getExtId() const noexcept { return ntohs(extId_); }
    void setExtId(uint16_t extensionId) noexcept { extId_ = htons(extensionId); }

    [[nodiscard]] uint16_t getExtLength() const noexcept { return ntohs(extLength_); }
    void setExtLength(uint16_t extensionLength) noexcept { extLength_ = htons(extensionLength); }

    // Computes RTP header length in bytes. Caller must ensure the underlying buffer
    // contains at least MIN_SIZE + cc_ * 4 + (extension_ ? 4 : 0) bytes.
    [[nodiscard]] int getHeaderLength() const noexcept
    {
        const int base = MIN_SIZE + static_cast<int>(cc_) * 4;
        if (!extension_) {
            return base;
        }
        const auto* bytes = reinterpret_cast<const uint8_t*>(this);
        const uint16_t extWords = static_cast<uint16_t>(
            (static_cast<uint16_t>(bytes[base + 2]) << 8) | bytes[base + 3]);
        return base + 4 + static_cast<int>(extWords) * 4;
    }

private:
    uint8_t cc_ : 4;
    uint8_t extension_ : 1;
    uint8_t padding_ : 1;
    uint8_t version_ : 2;
    uint8_t payloadType_ : 7;
    uint8_t marker_ : 1;
    uint16_t seqNumber_;
    uint32_t timestamp_;
    uint32_t ssrc_;
    uint16_t extId_;
    uint16_t extLength_;
};

static_assert(sizeof(RTPHeader) == 16, "Unexpected RTPHeader wire size");

#endif /* RTPHEADER_H_ */

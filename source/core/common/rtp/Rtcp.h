// Copyright (C) <2012> Pedro Rodriguez (erizo / original OWT-Server contributor)
// Copyright (C) <2019> Intel Corporation
// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0
//
// Derived from Open WebRTC Toolkit (owt-server) legacy RTP helpers; see NOTICE.

/*
 * Rtcp.h
 */

#ifndef RTCP_H_
#define RTCP_H_

#include <array>
#include <cstdint>
#include <netinet/in.h>

class RTCPHeader {
public:
    constexpr RTCPHeader() noexcept
        : rc_or_fmt_(0)
        , padding_(0)
        , version_(2)
        , packetType_(0)
        , length_(0)
        , ssrc_(0)
    {
    }

    [[nodiscard]] uint8_t getRCOrFMT() const noexcept { return rc_or_fmt_; }
    void setRCOrFMT(uint8_t rc_or_fmt) noexcept { rc_or_fmt_ = rc_or_fmt; }

    [[nodiscard]] uint8_t getVersion() const noexcept { return version_; }
    void setVersion(uint8_t ver) noexcept { version_ = ver; }

    [[nodiscard]] uint8_t getPacketType() const noexcept { return packetType_; }
    void setPacketType(uint8_t packetType) noexcept { packetType_ = packetType; }

    [[nodiscard]] uint16_t getLength() const noexcept { return ntohs(length_); }
    void setLength(uint16_t length) noexcept { length_ = htons(length); }

    [[nodiscard]] uint32_t getSSRC() const noexcept { return ntohl(ssrc_); }
    void setSSRC(uint32_t ssrc) noexcept { ssrc_ = htonl(ssrc); }

private:
    uint8_t rc_or_fmt_ : 5;
    uint8_t padding_ : 1;
    uint8_t version_ : 2;
    uint8_t packetType_;
    uint16_t length_;
    uint32_t ssrc_;
};

static_assert(sizeof(RTCPHeader) == 8, "Unexpected RTCPHeader wire size");

class ReportBlock {
public:
    constexpr ReportBlock() noexcept
        : sourceSsrc_(0)
        , fractionLost_(0)
        , cumulativeLost_{}
        , highestSeqNumber_(0)
        , jitter_(0)
        , lsr_(0)
        , dlsr_(0)
    {
    }

    [[nodiscard]] uint32_t getSourceSSRC() const noexcept { return ntohl(sourceSsrc_); }
    void setSourceSSRC(uint32_t sourceSsrc) noexcept { sourceSsrc_ = htonl(sourceSsrc); }

    [[nodiscard]] uint8_t getFractionLost() const noexcept { return fractionLost_; }
    void setFractionLost(uint8_t fracLost) noexcept { fractionLost_ = fracLost; }

    [[nodiscard]] uint32_t getCumulativeLost() const noexcept
    {
        return (static_cast<uint32_t>(cumulativeLost_[0]) << 16) |
               (static_cast<uint32_t>(cumulativeLost_[1]) << 8) |
               static_cast<uint32_t>(cumulativeLost_[2]);
    }

    void setCumulativeLost(uint32_t cumulativeLost) noexcept
    {
        cumulativeLost_[0] = static_cast<uint8_t>((cumulativeLost >> 16) & 0xffu);
        cumulativeLost_[1] = static_cast<uint8_t>((cumulativeLost >> 8) & 0xffu);
        cumulativeLost_[2] = static_cast<uint8_t>(cumulativeLost & 0xffu);
    }

    [[nodiscard]] uint32_t getHighestSeqNumber() const noexcept { return ntohl(highestSeqNumber_); }
    void setHighestSeqNumber(uint32_t seqNumber) noexcept { highestSeqNumber_ = htonl(seqNumber); }

    [[nodiscard]] uint32_t getJitter() const noexcept { return ntohl(jitter_); }
    void setJitter(uint32_t jitter) noexcept { jitter_ = htonl(jitter); }

    [[nodiscard]] uint32_t getLSR() const noexcept { return ntohl(lsr_); }
    void setLSR(uint32_t lsr) noexcept { lsr_ = htonl(lsr); }

    [[nodiscard]] uint32_t getDLSR() const noexcept { return ntohl(dlsr_); }
    void setDLSR(uint32_t dlsr) noexcept { dlsr_ = htonl(dlsr); }

private:
    uint32_t sourceSsrc_;
    uint8_t fractionLost_;
    std::array<uint8_t, 3> cumulativeLost_{};
    uint32_t highestSeqNumber_;
    uint32_t jitter_;
    uint32_t lsr_;
    uint32_t dlsr_;
};

static_assert(sizeof(ReportBlock) == 24, "Unexpected ReportBlock wire size");

class RTCPFeedbackHeader {
public:
    constexpr RTCPFeedbackHeader() noexcept : sourceSsrc_(0) {}

    [[nodiscard]] RTCPHeader& getRTCPHeader() noexcept { return rtcp_; }
    [[nodiscard]] const RTCPHeader& getRTCPHeader() const noexcept { return rtcp_; }

    [[nodiscard]] uint32_t getSourceSSRC() const noexcept { return ntohl(sourceSsrc_); }
    void setSourceSSRC(uint32_t sourceSsrc) noexcept { sourceSsrc_ = htonl(sourceSsrc); }

private:
    RTCPHeader rtcp_;
    uint32_t sourceSsrc_;
};

static_assert(sizeof(RTCPFeedbackHeader) == 12, "Unexpected RTCPFeedbackHeader wire size");

class GenericNACK {
public:
    constexpr GenericNACK() noexcept : packetId_(0), bitMask_(0) {}

    [[nodiscard]] uint16_t getPacketId() const noexcept { return ntohs(packetId_); }
    void setPacketId(uint16_t packetId) noexcept { packetId_ = htons(packetId); }

    [[nodiscard]] uint16_t getBitMask() const noexcept { return ntohs(bitMask_); }
    void setBitMask(uint16_t bitMask) noexcept { bitMask_ = htons(bitMask); }

private:
    uint16_t packetId_;
    uint16_t bitMask_;
};

static_assert(sizeof(GenericNACK) == 4, "Unexpected GenericNACK wire size");

class SenderReport {
public:
    constexpr SenderReport() noexcept
        : ntp_timestamp_hi_(0)
        , ntp_timestamp_lo_(0)
        , rtp_timestamp_(0)
        , packetCount_(0)
        , octetCount_(0)
    {
    }

    [[nodiscard]] RTCPHeader& getRTCPHeader() noexcept { return rtcp_; }
    [[nodiscard]] const RTCPHeader& getRTCPHeader() const noexcept { return rtcp_; }

    [[nodiscard]] uint32_t getNTPTimestampHighBits() const noexcept { return ntohl(ntp_timestamp_hi_); }
    void setNTPTimestampHighBits(uint32_t ntp_timestamp_hi) noexcept { ntp_timestamp_hi_ = htonl(ntp_timestamp_hi); }

    [[nodiscard]] uint32_t getNTPTimestampLowBits() const noexcept { return ntohl(ntp_timestamp_lo_); }
    void setNTPTimestampLowBits(uint32_t ntp_timestamp_lo) noexcept { ntp_timestamp_lo_ = htonl(ntp_timestamp_lo); }

    [[nodiscard]] uint32_t getRTPTimestamp() const noexcept { return ntohl(rtp_timestamp_); }
    void setRTPTimestamp(uint32_t rtp_timestamp) noexcept { rtp_timestamp_ = htonl(rtp_timestamp); }

    [[nodiscard]] uint32_t getPacketCount() const noexcept { return ntohl(packetCount_); }
    void setPacketCount(uint32_t packetCount) noexcept { packetCount_ = htonl(packetCount); }

    [[nodiscard]] uint32_t getOctetCount() const noexcept { return ntohl(octetCount_); }
    void setOctetCount(uint32_t octetCount) noexcept { octetCount_ = htonl(octetCount); }

private:
    RTCPHeader rtcp_;
    uint32_t ntp_timestamp_hi_;
    uint32_t ntp_timestamp_lo_;
    uint32_t rtp_timestamp_;
    uint32_t packetCount_;
    uint32_t octetCount_;
};

static_assert(sizeof(SenderReport) == 28, "Unexpected SenderReport wire size");

#endif /* RTCP_H_ */

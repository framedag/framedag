// Copyright (C) <2012> Pedro Rodriguez (erizo / original OWT-Server contributor)
// Copyright (C) <2019> Intel Corporation
// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0
//
// Derived from Open WebRTC Toolkit (owt-server) legacy RTP helpers; see NOTICE.

/*
 * RtpHeaderExt.h
 */

#ifndef RTPHEADEREXT_H_
#define RTPHEADEREXT_H_

#include <array>
#include <cstdint>

class RTPExtensionTransmissionTimeOffset {
public:
    static constexpr int SIZE = 4;

    constexpr RTPExtensionTransmissionTimeOffset() noexcept
        : length_(2)
        , id_(2)
        , payload_{}
    {
    }

    void init() noexcept
    {
        length_ = 2;
        id_ = 2;
        payload_[0] = 0;
        payload_[1] = 0;
        payload_[2] = 0;
    }

    [[nodiscard]] uint8_t getId() const noexcept { return static_cast<uint8_t>(id_); }
    void setId(uint8_t id) noexcept { id_ = id; }

    [[nodiscard]] uint8_t getLength() const noexcept { return static_cast<uint8_t>(length_); }

    [[nodiscard]] uint32_t getPayload() const noexcept
    {
        return (static_cast<uint32_t>(payload_[0]) << 16) |
               (static_cast<uint32_t>(payload_[1]) << 8) |
               static_cast<uint32_t>(payload_[2]);
    }

    void setPayload(uint32_t pl) noexcept
    {
        payload_[0] = static_cast<uint8_t>((pl >> 16) & 0xffu);
        payload_[1] = static_cast<uint8_t>((pl >> 8) & 0xffu);
        payload_[2] = static_cast<uint8_t>(pl & 0xffu);
    }

private:
    uint8_t length_ : 4;
    uint8_t id_ : 4;
    std::array<uint8_t, 3> payload_{};
};

static_assert(sizeof(RTPExtensionTransmissionTimeOffset) == 4,
              "Unexpected RTPExtensionTransmissionTimeOffset wire size");

#endif /* RTPHEADEREXT_H_ */

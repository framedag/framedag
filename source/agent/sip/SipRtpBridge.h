// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_SIP_RTP_BRIDGE_H_
#define FRAMEDAG_SIP_RTP_BRIDGE_H_

#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <asio/io_context.hpp>
#include <asio/ip/udp.hpp>

#include <MediaFramePipeline.h>
#include <logger.h>

namespace framedag_sip {

class SipRtpBridge final : public framedag_base::FrameSource, public framedag_base::FrameDestination {
    DECLARE_LOGGER();

public:
    explicit SipRtpBridge(std::string localIp = "127.0.0.1");
    ~SipRtpBridge() override;

    SipRtpBridge(const SipRtpBridge&) = delete;
    SipRtpBridge& operator=(const SipRtpBridge&) = delete;
    SipRtpBridge(SipRtpBridge&&) = delete;
    SipRtpBridge& operator=(SipRtpBridge&&) = delete;

    [[nodiscard]] bool bind();
    void setRemote(std::string_view remoteIp, uint16_t audioPort, uint16_t videoPort);
    void start();
    void stop();

    [[nodiscard]] uint16_t localAudioPort() const noexcept { return m_localAudioPort; }
    [[nodiscard]] uint16_t localVideoPort() const noexcept { return m_localVideoPort; }

    // FrameDestination (outbound session -> SIP peer)
    void onFrame(const framedag_base::Frame& frame) override;

    [[nodiscard]] uint64_t packetsIn() const noexcept { return m_packetsIn.load(std::memory_order_acquire); }
    [[nodiscard]] uint64_t packetsOut() const noexcept { return m_packetsOut.load(std::memory_order_acquire); }

private:
    void receiveLoop(asio::ip::udp::socket& sock, bool isVideo);
    void sendRtpPacket(asio::ip::udp::socket& sock,
                       const asio::ip::udp::endpoint& dst,
                       uint8_t pt,
                       uint16_t& seq,
                       uint32_t ts,
                       uint32_t ssrc,
                       bool marker,
                       std::span<const uint8_t> payload);

    std::string m_localIp;
    asio::io_context m_ioc;
    asio::ip::udp::socket m_audioSock;
    asio::ip::udp::socket m_videoSock;
    uint16_t m_localAudioPort = 0;
    uint16_t m_localVideoPort = 0;

    asio::ip::udp::endpoint m_remoteAudioEp;
    asio::ip::udp::endpoint m_remoteVideoEp;
    std::atomic<bool> m_hasRemoteAudio{false};
    std::atomic<bool> m_hasRemoteVideo{false};

    uint16_t m_audioSeq = 1;
    uint16_t m_videoSeq = 1;
    uint32_t m_audioSsrc = 0x51A00001;
    uint32_t m_videoSsrc = 0x51B00002;

    std::atomic<bool> m_running{false};
    std::atomic<uint64_t> m_packetsIn{0};
    std::atomic<uint64_t> m_packetsOut{0};
    std::jthread m_audioRxThread;
    std::jthread m_videoRxThread;
};

} // namespace framedag_sip

#endif // FRAMEDAG_SIP_RTP_BRIDGE_H_

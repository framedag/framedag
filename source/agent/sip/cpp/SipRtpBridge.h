// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_SIP_RTP_BRIDGE_H_
#define OWT_SIP_RTP_BRIDGE_H_

#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

#include <MediaFramePipeline.h>
#include <logger.h>

namespace owt_sip {

class SipRtpBridge final : public owt_base::FrameSource, public owt_base::FrameDestination {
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

    // FrameDestination (outbound room -> SIP peer)
    void onFrame(const owt_base::Frame& frame) override;

    [[nodiscard]] uint64_t packetsIn() const noexcept { return m_packetsIn.load(std::memory_order_acquire); }
    [[nodiscard]] uint64_t packetsOut() const noexcept { return m_packetsOut.load(std::memory_order_acquire); }

private:
    void receiveLoop(boost::asio::ip::udp::socket& sock, bool isVideo);
    void sendRtpPacket(boost::asio::ip::udp::socket& sock,
                       const boost::asio::ip::udp::endpoint& dst,
                       uint8_t pt,
                       uint16_t& seq,
                       uint32_t ts,
                       uint32_t ssrc,
                       bool marker,
                       std::span<const uint8_t> payload);

    std::string m_localIp;
    boost::asio::io_context m_ioc;
    boost::asio::ip::udp::socket m_audioSock;
    boost::asio::ip::udp::socket m_videoSock;
    uint16_t m_localAudioPort = 0;
    uint16_t m_localVideoPort = 0;

    boost::asio::ip::udp::endpoint m_remoteAudioEp;
    boost::asio::ip::udp::endpoint m_remoteVideoEp;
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

} // namespace owt_sip

#endif // OWT_SIP_RTP_BRIDGE_H_

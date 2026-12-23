// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "SipRtpBridge.h"

#include <array>
#include <cstring>
#include <poll.h>
#include <span>

#include <Metrics.h>

namespace framedag_sip {

DEFINE_LOGGER(SipRtpBridge, "framedag.SipRtpBridge");

namespace {

constexpr size_t kMaxRtpPayload = 1200;

framedag_base::FrameFormat payloadTypeToFormat(uint8_t pt, bool isVideo)
{
    if (!isVideo) {
        if (pt == 0) return framedag_base::FRAME_FORMAT_PCMU;
        if (pt == 8) return framedag_base::FRAME_FORMAT_PCMA;
        if (pt == 111) return framedag_base::FRAME_FORMAT_OPUS;
        return framedag_base::FRAME_FORMAT_PCMU;
    }
    if (pt == 97) return framedag_base::FRAME_FORMAT_H264;
    return framedag_base::FRAME_FORMAT_VP8;
}

uint8_t formatToPayloadType(framedag_base::FrameFormat fmt)
{
    switch (fmt) {
        case framedag_base::FRAME_FORMAT_PCMU: return 0;
        case framedag_base::FRAME_FORMAT_PCMA: return 8;
        case framedag_base::FRAME_FORMAT_OPUS: return 111;
        case framedag_base::FRAME_FORMAT_H264: return 97;
        case framedag_base::FRAME_FORMAT_VP8:
        default: return 96;
    }
}

void writeU16Be(uint8_t* p, uint16_t v)
{
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

void writeU32Be(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

uint32_t readU32Be(const uint8_t* p)
{
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

} // namespace

SipRtpBridge::SipRtpBridge(std::string localIp)
    : m_localIp(localIp.empty() ? "127.0.0.1" : std::move(localIp))
    , m_audioSock(m_ioc)
    , m_videoSock(m_ioc)
{
}

SipRtpBridge::~SipRtpBridge()
{
    stop();
}

bool SipRtpBridge::bind()
{
    try {
        const auto addr = asio::ip::make_address(m_localIp);
        asio::ip::udp::endpoint ep(addr, 0);
        m_audioSock.open(ep.protocol());
        m_audioSock.bind(ep);
        m_localAudioPort = m_audioSock.local_endpoint().port();

        m_videoSock.open(ep.protocol());
        m_videoSock.bind(ep);
        m_localVideoPort = m_videoSock.local_endpoint().port();
        return true;
    } catch (const std::exception& ex) {
        ELOG_ERROR("Failed to bind SIP RTP UDP sockets: %s", ex.what());
        return false;
    }
}

void SipRtpBridge::setRemote(std::string_view remoteIp, uint16_t audioPort, uint16_t videoPort)
{
    const std::string remoteIpStr(remoteIp);
    try {
        const auto addr = asio::ip::make_address(remoteIpStr);
        if (audioPort > 0) {
            m_remoteAudioEp = asio::ip::udp::endpoint(addr, audioPort);
            m_hasRemoteAudio.store(true, std::memory_order_release);
        }
        if (videoPort > 0) {
            m_remoteVideoEp = asio::ip::udp::endpoint(addr, videoPort);
            m_hasRemoteVideo.store(true, std::memory_order_release);
        }
    } catch (const std::exception& ex) {
        ELOG_ERROR("Invalid remote RTP endpoint %s: %s", remoteIpStr.c_str(), ex.what());
    }
}

void SipRtpBridge::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (m_audioSock.is_open()) {
        m_audioRxThread = std::jthread([this] { receiveLoop(m_audioSock, false); });
    }
    if (m_videoSock.is_open()) {
        m_videoRxThread = std::jthread([this] { receiveLoop(m_videoSock, true); });
    }
}

void SipRtpBridge::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (m_audioRxThread.joinable()) m_audioRxThread.join();
    if (m_videoRxThread.joinable()) m_videoRxThread.join();
    std::error_code ec;
    if (m_audioSock.is_open()) {
        m_audioSock.cancel(ec);
        m_audioSock.close(ec);
    }
    if (m_videoSock.is_open()) {
        m_videoSock.cancel(ec);
        m_videoSock.close(ec);
    }
}

void SipRtpBridge::sendRtpPacket(asio::ip::udp::socket& sock,
                                 const asio::ip::udp::endpoint& dst,
                                 uint8_t pt,
                                 uint16_t& seq,
                                 uint32_t ts,
                                 uint32_t ssrc,
                                 bool marker,
                                 std::span<const uint8_t> payload)
{
    if (!sock.is_open() || payload.empty()) {
        return;
    }
    std::array<uint8_t, 12> header{};
    header[0] = 0x80; // V=2
    header[1] = static_cast<uint8_t>((marker ? 0x80 : 0x00) | (pt & 0x7F));
    writeU16Be(header.data() + 2, seq++);
    writeU32Be(header.data() + 4, ts);
    writeU32Be(header.data() + 8, ssrc);

    const std::array<asio::const_buffer, 2> buffers{
        asio::buffer(header),
        asio::buffer(payload.data(), payload.size()),
    };
    std::error_code ec;
    sock.send_to(buffers, dst, 0, ec);
    if (!ec) {
        m_packetsOut.fetch_add(1, std::memory_order_relaxed);
        framedag_base::MetricsRegistry::instance().incrementCounter(
            "framedag_sip_rtp_packets_out_total", 1.0, "Total outbound SIP RTP packets");
    }
}

void SipRtpBridge::onFrame(const framedag_base::Frame& frame)
{
    if (!frame.payload || frame.length == 0) {
        return;
    }
    const bool isAudio = (frame.format == framedag_base::FRAME_FORMAT_PCMU ||
                          frame.format == framedag_base::FRAME_FORMAT_PCMA ||
                          frame.format == framedag_base::FRAME_FORMAT_OPUS);
    const bool isVideo = (frame.format == framedag_base::FRAME_FORMAT_VP8 ||
                          frame.format == framedag_base::FRAME_FORMAT_H264);

    if (isAudio && m_hasRemoteAudio.load(std::memory_order_acquire)) {
        const uint8_t pt = formatToPayloadType(frame.format);
        sendRtpPacket(m_audioSock, m_remoteAudioEp, pt, m_audioSeq,
                      frame.timeStamp, m_audioSsrc, false,
                      std::span<const uint8_t>(frame.payload, frame.length));
        return;
    }

    if (isVideo && m_hasRemoteVideo.load(std::memory_order_acquire)) {
        const uint8_t pt = formatToPayloadType(frame.format);
        if (frame.format == framedag_base::FRAME_FORMAT_H264 && frame.length > kMaxRtpPayload) {
            // Simple RFC 6184 FU-A fragmentation
            const uint8_t nalHeader = frame.payload[0];
            const uint8_t nri = nalHeader & 0x60;
            const uint8_t nalType = nalHeader & 0x1F;
            size_t offset = 1;
            bool first = true;
            while (offset < frame.length) {
                const size_t chunk = std::min(kMaxRtpPayload - 2, frame.length - offset);
                const bool last = (offset + chunk >= frame.length);
                std::array<uint8_t, 2 + kMaxRtpPayload> fu{};
                fu[0] = static_cast<uint8_t>(nri | 28); // FU-A
                fu[1] = static_cast<uint8_t>((first ? 0x80 : 0x00) | (last ? 0x40 : 0x00) | nalType);
                std::memcpy(fu.data() + 2, frame.payload + offset, chunk);
                sendRtpPacket(m_videoSock, m_remoteVideoEp, pt, m_videoSeq,
                              frame.timeStamp, m_videoSsrc, last,
                              std::span<const uint8_t>(fu.data(), 2 + chunk));
                offset += chunk;
                first = false;
            }
        } else {
            sendRtpPacket(m_videoSock, m_remoteVideoEp, pt, m_videoSeq,
                          frame.timeStamp, m_videoSsrc, true,
                          std::span<const uint8_t>(frame.payload, frame.length));
        }
    }
}

void SipRtpBridge::receiveLoop(asio::ip::udp::socket& sock, bool isVideo)
{
    std::array<uint8_t, 2048> buf{};
    std::vector<uint8_t> fuaReassembly;
    while (m_running.load(std::memory_order_acquire)) {
        struct pollfd pfd{};
        pfd.fd = sock.native_handle();
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, 50);
        if (pr <= 0 || !(pfd.revents & POLLIN)) {
            continue;
        }
        asio::ip::udp::endpoint sender;
        std::error_code ec;
        const size_t n = sock.receive_from(asio::buffer(buf), sender, 0, ec);
        if (ec) {
            if (!m_running.load(std::memory_order_acquire)) {
                break;
            }
            continue;
        }
        if (n < 12 || ((buf[0] >> 6) & 0x03) != 2) {
            continue;
        }
        const uint8_t cc = buf[0] & 0x0F;
        const bool hasExt = (buf[0] & 0x10) != 0;
        const uint8_t pt = buf[1] & 0x7F;
        const uint32_t ts = readU32Be(buf.data() + 4);
        size_t hdrLen = 12 + static_cast<size_t>(cc) * 4;
        if (hdrLen > n) continue;
        if (hasExt) {
            if (hdrLen + 4 > n) continue;
            const uint16_t extWords =
                static_cast<uint16_t>((static_cast<uint16_t>(buf[hdrLen + 2]) << 8) | buf[hdrLen + 3]);
            hdrLen += 4 + static_cast<size_t>(extWords) * 4;
            if (hdrLen > n) continue;
        }
        const uint8_t* payload = buf.data() + hdrLen;
        const size_t payloadLen = n - hdrLen;
        if (payloadLen == 0) continue;

        m_packetsIn.fetch_add(1, std::memory_order_relaxed);
        framedag_base::MetricsRegistry::instance().incrementCounter(
            "framedag_sip_rtp_packets_in_total", 1.0, "Total inbound SIP RTP packets");

        const auto fmt = payloadTypeToFormat(pt, isVideo);
        if (isVideo && fmt == framedag_base::FRAME_FORMAT_H264 && payloadLen >= 2 &&
            (payload[0] & 0x1F) == 28) {
            // RFC 6184 FU-A reassembly
            const bool start = (payload[1] & 0x80) != 0;
            const bool end = (payload[1] & 0x40) != 0;
            const uint8_t origNal = static_cast<uint8_t>((payload[0] & 0xE0) | (payload[1] & 0x1F));
            if (start) {
                fuaReassembly.clear();
                fuaReassembly.push_back(origNal);
            }
            if (!fuaReassembly.empty()) {
                fuaReassembly.insert(fuaReassembly.end(), payload + 2, payload + payloadLen);
                if (end) {
                    framedag_base::Frame frame{};
                    frame.format = fmt;
                    frame.payload = fuaReassembly.data();
                    frame.length = static_cast<uint32_t>(fuaReassembly.size());
                    frame.timeStamp = ts;
                    frame.additionalInfo.video.isKeyFrame = ((origNal & 0x1F) == 5);
                    deliverFrame(frame);
                    fuaReassembly.clear();
                }
            }
            continue;
        }

        framedag_base::Frame frame{};
        frame.format = fmt;
        frame.payload = const_cast<uint8_t*>(payload);
        frame.length = static_cast<uint32_t>(payloadLen);
        frame.timeStamp = ts;
        if (!isVideo) {
            frame.additionalInfo.audio.sampleRate = (fmt == framedag_base::FRAME_FORMAT_OPUS) ? 48000 : 8000;
            frame.additionalInfo.audio.channels = (fmt == framedag_base::FRAME_FORMAT_OPUS) ? 2 : 1;
        } else {
            frame.additionalInfo.video.isKeyFrame = true;
        }
        deliverFrame(frame);
    }
}

} // namespace framedag_sip

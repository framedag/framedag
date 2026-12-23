// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "VideoReceiveAdapter.h"

#include <cassert>
#include <cstring>
#include <variant>

#include <api/rtp_parameters.h>
#include <modules/rtp_rtcp/source/rtp_header_extensions.h>
#include <modules/rtp_rtcp/source/rtp_packet_received.h>
#include <modules/rtp_rtcp/source/video_rtp_depacketizer_vp9.h>
#include <modules/video_coding/include/video_error_codes.h>
#include <rtc_base/event.h>
#include <rtc_base/logging.h>
#include <rtc_base/time_utils.h>
#include <rtputils.h>

using namespace framedag_base;

namespace rtc_adapter {

namespace {

constexpr size_t kInitialBufferSize = 8192;
constexpr uint32_t kMaxSpatialLayers = 5;
constexpr uint32_t kMaxTemporalLayers = 4;

} // namespace

bool VideoReceiveAdapterImpl::AdapterDecoder::Configure(const Settings& settings)
{
    RTC_DLOG(LS_INFO) << "AdapterDecoder Configure";
    m_codec = settings.codec_type();
    if (m_frameBuffer.capacity() < kInitialBufferSize) {
        m_frameBuffer.reserve(kInitialBufferSize);
    }
    return true;
}

int32_t VideoReceiveAdapterImpl::AdapterDecoder::Decode(const webrtc::EncodedImage& encodedImage,
                                                        int64_t /*render_time_ms*/)
{
    RTC_DLOG(LS_VERBOSE) << "AdapterDecoder Decode";
    framedag_base::FrameFormat format = FRAME_FORMAT_UNKNOWN;

    switch (m_codec) {
        case webrtc::VideoCodecType::kVideoCodecVP8:  format = FRAME_FORMAT_VP8; break;
        case webrtc::VideoCodecType::kVideoCodecVP9:  format = FRAME_FORMAT_VP9; break;
        case webrtc::VideoCodecType::kVideoCodecH264: format = FRAME_FORMAT_H264; break;
        case webrtc::VideoCodecType::kVideoCodecH265: format = FRAME_FORMAT_H265; break;
        case webrtc::VideoCodecType::kVideoCodecAV1:  format = FRAME_FORMAT_AV1; break;
        default:
            RTC_LOG(LS_WARNING) << "Unknown FORMAT";
            return 0;
    }

    if (encodedImage.size() > 0 && encodedImage.data()) {
        if (encodedImage.size() > m_frameBuffer.capacity()) {
            m_frameBuffer.reserve(encodedImage.size() * 2);
            RTC_DLOG(LS_INFO) << "AdapterDecoder increase buffer capacity: "
                              << m_frameBuffer.capacity();
        }
        m_frameBuffer.assign(encodedImage.data(), encodedImage.data() + encodedImage.size());
    } else {
        m_frameBuffer.clear();
    }

    if (encodedImage._encodedWidth > 0 && encodedImage._encodedHeight > 0) {
        m_width = static_cast<uint16_t>(encodedImage._encodedWidth);
        m_height = static_cast<uint16_t>(encodedImage._encodedHeight);
    }

    Frame frame{};
    frame.format = format;
    frame.payload = m_frameBuffer.empty() ? nullptr : m_frameBuffer.data();
    frame.length = static_cast<uint32_t>(m_frameBuffer.size());
    frame.timeStamp = encodedImage.RtpTimestamp();
    frame.additionalInfo.video.width = m_width;
    frame.additionalInfo.video.height = m_height;
    frame.additionalInfo.video.isKeyFrame =
        (encodedImage._frameType == webrtc::VideoFrameType::kVideoFrameKey);

    if (m_parent) {
        if (m_parent->m_frameListener) {
            m_parent->m_frameListener->onAdapterFrame(frame);
        }
        if (m_parent->m_statsListener) {
            bool statsChanged = false;
            if (format != m_parent->m_format) {
                m_parent->m_format = format;
                statsChanged = true;
            }
            if ((m_parent->m_width != m_width) || (m_parent->m_height != m_height)) {
                m_parent->m_width = m_width;
                m_parent->m_height = m_height;
                statsChanged = true;
            }
            if (statsChanged) {
                AdapterStats stats{
                    m_parent->m_width,
                    m_parent->m_height,
                    m_parent->m_format
                };
                m_parent->m_statsListener->onAdapterStats(stats);
            }
        }
        if (m_parent->m_isWaitingKeyFrame.exchange(false, std::memory_order_acq_rel)) {
            return WEBRTC_VIDEO_CODEC_OK_REQUEST_KEYFRAME;
        }
    }
    return 0;
}

VideoReceiveAdapterImpl::VideoReceiveAdapterImpl(CallOwner* owner, const RtcAdapter::Config& config)
    : m_config(config)
    , m_format(framedag_base::FRAME_FORMAT_UNKNOWN)
    , m_width(0)
    , m_height(0)
    , m_frameListener(config.frame_listener)
    , m_rtcpListener(config.rtp_listener)
    , m_statsListener(config.stats_listener)
    , m_alive(std::make_shared<std::atomic<bool>>(true))
    , m_isWaitingKeyFrame(false)
    , m_owner(owner)
{
    assert(m_owner != nullptr);
    if (m_config.transport_cc > 0) {
        m_extensions.Register<webrtc::TransportSequenceNumber>(
            webrtc::RtpHeaderExtensionId(m_config.transport_cc));
    }
    if (m_config.mid_ext > 0) {
        m_extensions.Register<webrtc::RtpMid>(
            webrtc::RtpHeaderExtensionId(m_config.mid_ext));
    }
    CreateReceiveVideo();
}

VideoReceiveAdapterImpl::~VideoReceiveAdapterImpl()
{
    m_alive->store(false, std::memory_order_release);
    webrtc::Event done;
    taskQueue()->PostTask([this, &done]() {
        if (m_videoRecvStream) {
            RTC_DLOG(LS_INFO) << "Destroy VideoReceiveStream with SSRC: " << m_config.ssrc;
            m_videoRecvStream->Stop();
            if (auto c = call()) {
                c->DestroyVideoReceiveStream(m_videoRecvStream);
            }
            m_videoRecvStream = nullptr;
        }
        done.Set();
    });
    done.Wait(webrtc::Event::kForever);
}

void VideoReceiveAdapterImpl::OnFrame(const webrtc::VideoFrame& /*video_frame*/) {}

void VideoReceiveAdapterImpl::CreateReceiveVideo()
{
    webrtc::Event done;
    taskQueue()->PostTask([this, &done]() {
        if (!m_videoRecvStream && call()) {
            RTC_LOG(LS_INFO) << "Create VideoReceiveStream with SSRC: " << m_config.ssrc;
            webrtc::VideoReceiveStreamInterface::Config videoRecvConfig(this, this);
            videoRecvConfig.rtp.remote_ssrc = m_config.ssrc;
            videoRecvConfig.rtp.rtcp_mode = webrtc::RtcpMode::kReducedSize;
            videoRecvConfig.rtp.red_payload_type = RED_90000_PT;
            videoRecvConfig.rtp.nack.rtp_history_ms = 500;
            videoRecvConfig.renderer = this;

            auto addDecoder = [&](int pt, webrtc::VideoCodecType type) {
                webrtc::VideoReceiveStreamInterface::Decoder decoder;
                decoder.payload_type = pt;
                decoder.video_format = webrtc::SdpVideoFormat(webrtc::CodecTypeToPayloadString(type));
                videoRecvConfig.decoders.push_back(decoder);
            };
            addDecoder(VP8_90000_PT, webrtc::VideoCodecType::kVideoCodecVP8);
            addDecoder(VP9_90000_PT, webrtc::VideoCodecType::kVideoCodecVP9);
            addDecoder(H264_90000_PT, webrtc::VideoCodecType::kVideoCodecH264);
            addDecoder(H265_90000_PT, webrtc::VideoCodecType::kVideoCodecH265);
            addDecoder(AV1_90000_PT, webrtc::VideoCodecType::kVideoCodecAV1);

            m_videoRecvStream = call()->CreateVideoReceiveStream(std::move(videoRecvConfig));
            m_videoRecvStream->Start();
            call()->SignalChannelNetworkState(webrtc::MediaType::VIDEO, webrtc::NetworkState::kNetworkUp);
        }
        done.Set();
    });
    done.Wait(webrtc::Event::kForever);
}

void VideoReceiveAdapterImpl::requestKeyFrame()
{
    m_isWaitingKeyFrame.store(true, std::memory_order_release);
}

void VideoReceiveAdapterImpl::setPreferredLayers(int spatialId, int temporalId)
{
    m_preferredSpatialId.store(spatialId, std::memory_order_release);
    m_preferredTemporalId.store(temporalId, std::memory_order_release);
}

std::vector<webrtc::SdpVideoFormat> VideoReceiveAdapterImpl::GetSupportedFormats() const
{
    return {
        webrtc::SdpVideoFormat(webrtc::CodecTypeToPayloadString(webrtc::VideoCodecType::kVideoCodecVP8)),
        webrtc::SdpVideoFormat(webrtc::CodecTypeToPayloadString(webrtc::VideoCodecType::kVideoCodecVP9)),
        webrtc::SdpVideoFormat(webrtc::CodecTypeToPayloadString(webrtc::VideoCodecType::kVideoCodecH264)),
        webrtc::SdpVideoFormat(webrtc::CodecTypeToPayloadString(webrtc::VideoCodecType::kVideoCodecH265)),
        webrtc::SdpVideoFormat(webrtc::CodecTypeToPayloadString(webrtc::VideoCodecType::kVideoCodecAV1))
    };
}

std::unique_ptr<webrtc::VideoDecoder> VideoReceiveAdapterImpl::Create(
    const webrtc::Environment& /*env*/,
    const webrtc::SdpVideoFormat& /*format*/)
{
    return std::make_unique<AdapterDecoder>(this);
}

int VideoReceiveAdapterImpl::onRtpData(char* data, int len)
{
    if (!data || len <= 0 || !m_alive->load(std::memory_order_acquire)) {
        return 0;
    }

    webrtc::RtpPacketReceived packet(&m_extensions, m_owner->env().clock().CurrentTime());
    if (!packet.Parse(reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(len))) {
        return 0;
    }

    const int preferredSpatial = m_preferredSpatialId.load(std::memory_order_acquire);
    const int preferredTemporal = m_preferredTemporalId.load(std::memory_order_acquire);
    if (packet.PayloadType() == VP9_90000_PT &&
        (preferredTemporal >= 0 || preferredSpatial >= 0)) {
        webrtc::RTPVideoHeader videoHeader;
        if (webrtc::VideoRtpDepacketizerVp9::ParseRtpPayload(
                packet.PayloadBuffer(), &videoHeader) > 0) {
            if (auto* vp9Header = std::get_if<webrtc::RTPVideoHeaderVP9>(
                    &videoHeader.video_type_header)) {
                if ((preferredSpatial >= 0 &&
                     vp9Header->spatial_idx <= kMaxSpatialLayers &&
                     vp9Header->spatial_idx > preferredSpatial) ||
                    (preferredTemporal >= 0 &&
                     vp9Header->temporal_idx <= kMaxTemporalLayers &&
                     vp9Header->temporal_idx > preferredTemporal)) {
                    return len;
                }
                if (vp9Header->spatial_idx == preferredSpatial &&
                    vp9Header->end_of_frame && !packet.Marker()) {
                    packet.SetMarker(true);
                }
            }
        }
    }

    auto alive = m_alive;
    taskQueue()->PostTask([this, alive, packet = std::move(packet)]() mutable {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (auto c = call()) {
            c->Receiver()->DeliverRtpPacket(
                webrtc::MediaType::VIDEO,
                std::move(packet),
                [](const webrtc::RtpPacketReceived&) { return false; });
        }
    });
    return len;
}

bool VideoReceiveAdapterImpl::SendRtp(std::span<const uint8_t> /*packet*/,
                                      const webrtc::PacketOptions& /*options*/)
{
    RTC_LOG(LS_WARNING) << "VideoReceiveAdapterImpl SendRtp called";
    return true;
}

bool VideoReceiveAdapterImpl::SendRtcp(std::span<const uint8_t> packet,
                                       const webrtc::PacketOptions& /*options*/)
{
    if (m_rtcpListener) {
        m_rtcpListener->onAdapterData(
            reinterpret_cast<char*>(const_cast<uint8_t*>(packet.data())),
            static_cast<int>(packet.size()));
        return true;
    }
    return false;
}

} // namespace rtc_adapter

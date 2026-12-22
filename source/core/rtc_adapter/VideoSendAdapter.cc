// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "VideoSendAdapter.h"

#include <cmath>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <api/rtp_parameters.h>
#include <api/video/video_codec_type.h>
#include <modules/pacing/packet_router.h>
#include <modules/rtp_rtcp/source/rtp_video_header.h>
#include <rtc_base/logging.h>
#include <rtputils.h>

using namespace owt_base;

namespace rtc_adapter {

namespace {

constexpr int kMaxRtpPacketSize = 1200;
constexpr double kBitrateNotifyDiffer = 0.2;
constexpr int kMaxNalsPerFrame = 128;

int getNextNaluPosition(const uint8_t* buffer, size_t bufferSize, bool& isAudOrSei, size_t& scLen)
{
    if (!buffer || bufferSize < 4) {
        return -1;
    }
    isAudOrSei = false;
    const uint8_t* head = buffer;
    const uint8_t* end = buffer + bufferSize - 3;
    while (head < end) {
        if (head[0]) {
            ++head;
            continue;
        }
        if (head[1]) {
            head += 2;
            continue;
        }
        if (head[2]) {
            if (head[2] == 0x01) {
                const uint8_t nalType = head[3] & 0x1F;
                if (nalType == 9 || nalType == 6) {
                    isAudOrSei = true;
                }
                scLen = 3;
                return static_cast<int>(head - buffer);
            }
            head += 3;
            continue;
        }
        if (head[3] != 0x01) {
            ++head;
            continue;
        }
        if (head + 1 >= end) {
            break;
        }
        const uint8_t nalType = head[4] & 0x1F;
        if (nalType == 9 || nalType == 6) {
            isAudOrSei = true;
        }
        scLen = 4;
        return static_cast<int>(head - buffer);
    }
    return -1;
}

// Returns original span (zero-copy) when no AUD/SEI NALUs are present,
// otherwise writes filtered NALUs into `scratch` without mutating caller memory.
std::span<const uint8_t> filterAudAndSei(std::span<const uint8_t> payload,
                                         std::vector<uint8_t>& scratch)
{
    struct NalSpan {
        size_t offset;
        size_t size;
        bool drop;
    };

    std::vector<NalSpan> nals;
    nals.reserve(8);
    bool hasDropped = false;
    size_t pos = 0;

    while (static_cast<int>(nals.size()) < kMaxNalsPerFrame && pos < payload.size()) {
        bool isAudOrSei = false;
        size_t scLen = 4;
        const int rel = getNextNaluPosition(payload.data() + pos, payload.size() - pos, isAudOrSei, scLen);
        if (rel < 0) {
            break;
        }
        const size_t nalStart = pos + static_cast<size_t>(rel);
        nals.push_back(NalSpan{.offset = nalStart, .size = 0, .drop = isAudOrSei});
        if (isAudOrSei) {
            hasDropped = true;
        }
        pos = nalStart + scLen;
    }

    if (nals.empty() || !hasDropped) {
        return payload;
    }

    for (size_t i = 0; i < nals.size(); ++i) {
        nals[i].size = (i + 1 == nals.size())
                           ? (payload.size() - nals[i].offset)
                           : (nals[i + 1].offset - nals[i].offset);
    }

    scratch.clear();
    scratch.reserve(payload.size());
    for (const auto& nal : nals) {
        if (!nal.drop && nal.size > 0) {
            scratch.insert(scratch.end(),
                           payload.data() + nal.offset,
                           payload.data() + nal.offset + nal.size);
        }
    }
    return {scratch.data(), scratch.size()};
}

} // namespace

VideoSendAdapterImpl::VideoSendAdapterImpl(
    CallOwner* owner,
    const RtcAdapter::Config& config,
    SendBitrateObserver* ob)
    : m_config(config)
    , m_owner(owner)
    , m_bitrateObserver(ob)
    , m_feedbackListener(config.feedback_listener)
    , m_rtpListener(config.rtp_listener)
    , m_statsListener(config.stats_listener)
{
    m_ssrc = LocalSsrcGenerator::instance().create();
    if (m_owner && m_config.bandwidth_estimation) {
        m_transportControllerSend = m_owner->rtpTransportController();
    }
    init();
}

VideoSendAdapterImpl::~VideoSendAdapterImpl()
{
    runSyncOnQueue(m_owner ? m_owner->taskQueue() : nullptr, [this]() {
        if (m_transportControllerSend && m_rtpRtcp) {
            m_transportControllerSend->packet_router()->RemoveSendRtpModule(m_rtpRtcp.get());
            m_owner->deregisterVideoSender(m_ssrc);
        }
        std::unique_lock<std::shared_mutex> lock(m_rtpRtcpMutex);
        m_senderVideo.reset();
        m_rtpRtcp.reset();
    });
    LocalSsrcGenerator::instance().release(m_ssrc);
}

bool VideoSendAdapterImpl::init()
{
    if (!m_owner) {
        return false;
    }
    runSyncOnQueue(m_owner->taskQueue(), [this]() {
        m_clock = &m_owner->env().clock();
        m_retransmissionRateLimiter = std::make_unique<webrtc::RateLimiter>(m_clock, 1000);

        webrtc::RtpRtcpInterface::Configuration configuration;
        configuration.audio = false;
        configuration.receiver_only = false;
        configuration.outgoing_transport = this;
        configuration.intra_frame_callback = this;
        configuration.retransmission_rate_limiter = m_retransmissionRateLimiter.get();
        configuration.local_media_ssrc = m_ssrc;
        configuration.rtcp_mode = webrtc::RtcpMode::kReducedSize;

        if (m_config.mid_ext) {
            m_config.mid[sizeof(m_config.mid) - 1] = '\0';
            configuration.mid = std::string(m_config.mid);
        }

        if (m_transportControllerSend) {
            RTC_LOG(LS_INFO) << "TransportControllerSend set";
            m_transportControllerSend->OnNetworkAvailability(true);
            configuration.network_state_estimate_observer =
                m_transportControllerSend->network_state_estimate_observer();
            configuration.network_link_rtcp_observer =
                m_transportControllerSend->GetRtcpObserver();
            configuration.paced_sender = m_transportControllerSend->packet_sender();
            configuration.send_bitrate_observer = this;
        }

        m_rtpRtcp = webrtc::ModuleRtpRtcpImpl2::CreateSendModule(m_owner->env(), configuration);
        m_rtpRtcp->SetSendingStatus(true);
        m_rtpRtcp->SetSendingMediaStatus(true);
        m_rtpRtcp->SetRTCPStatus(webrtc::RtcpMode::kReducedSize);
        m_rtpRtcp->SetStorePacketsStatus(true, 600);

        if (m_config.transport_cc) {
            m_rtpRtcp->RegisterRtpHeaderExtension(
                webrtc::RtpExtension::kTransportSequenceNumberUri,
                webrtc::RtpHeaderExtensionId(m_config.transport_cc));
        }
        if (m_config.mid_ext) {
            m_rtpRtcp->RegisterRtpHeaderExtension(
                webrtc::RtpExtension::kMidUri,
                webrtc::RtpHeaderExtensionId(m_config.mid_ext));
        }
        m_rtpRtcp->SetMaxRtpPacketSize(kMaxRtpPacketSize);

        if (m_transportControllerSend) {
            m_transportControllerSend->packet_router()->AddSendRtpModule(m_rtpRtcp.get(), true);
            m_owner->registerVideoSender(m_ssrc);
        }

        webrtc::RTPSenderVideo::Config video_config;
        video_config.clock = m_clock;
        video_config.rtp_sender = m_rtpRtcp->RtpSender();
        video_config.field_trials = &m_owner->env().field_trials();
        video_config.send_queue = m_owner->taskQueue();
        if (m_config.red_payload) {
            video_config.red_payload_type = m_config.red_payload;
        }

        m_senderVideo = std::make_unique<webrtc::RTPSenderVideo>(video_config);
    });
    return true;
}

void VideoSendAdapterImpl::reset()
{
    m_keyFrameArrived.store(false, std::memory_order_release);
    m_timeStampOffset = 0;
}

void VideoSendAdapterImpl::onFrame(const Frame& frame)
{
    if (!frame.payload || frame.length == 0 || !m_clock) {
        return;
    }

    if (!m_keyFrameArrived.load(std::memory_order_acquire)) {
        if (!frame.additionalInfo.video.isKeyFrame) {
            RTC_DLOG(LS_INFO) << "Key frame has not arrived, send key-frame-request.";
            if (m_feedbackListener) {
                FeedbackMsg feedback(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
                m_feedbackListener->onFeedback(feedback);
            }
            return;
        }
        constexpr uint32_t kMsToRtpTimestamp = 90;
        m_timeStampOffset =
            static_cast<int64_t>(kMsToRtpTimestamp) * m_clock->TimeInMilliseconds() -
            static_cast<int64_t>(frame.timeStamp);
        m_keyFrameArrived.store(true, std::memory_order_release);
    }

    const uint32_t timeStamp = static_cast<uint32_t>(
        static_cast<int64_t>(frame.timeStamp) + m_timeStampOffset);
    const webrtc::Timestamp captureTime = m_clock->CurrentTime();

    if (frame.format != m_frameFormat ||
        frame.additionalInfo.video.width != m_frameWidth ||
        frame.additionalInfo.video.height != m_frameHeight) {
        m_frameFormat = frame.format;
        m_frameWidth = frame.additionalInfo.video.width;
        m_frameHeight = frame.additionalInfo.video.height;
    }

    webrtc::RTPVideoHeader h;
    h.frame_type = frame.additionalInfo.video.isKeyFrame
        ? webrtc::VideoFrameType::kVideoFrameKey
        : webrtc::VideoFrameType::kVideoFrameDelta;
    h.width = m_frameWidth;
    h.height = m_frameHeight;

    runSyncOnQueue(m_owner ? m_owner->taskQueue() : nullptr, [&]() {
        std::shared_lock<std::shared_mutex> lock(m_rtpRtcpMutex);
        if (!m_senderVideo || !m_rtpRtcp) {
            return;
        }
        const webrtc::TimeDelta expectedRetx = m_rtpRtcp->ExpectedRetransmissionTime();
        const std::span<const uint8_t> rawPayload(frame.payload, frame.length);

        switch (frame.format) {
            case FRAME_FORMAT_VP8: {
                h.codec = webrtc::VideoCodecType::kVideoCodecVP8;
                auto& vp8Header = h.video_type_header.emplace<webrtc::RTPVideoHeaderVP8>();
                vp8Header.InitRTPVideoHeaderVP8();
                m_senderVideo->SendVideo(
                    VP8_90000_PT, webrtc::kVideoCodecVP8, timeStamp, captureTime,
                    rawPayload, rawPayload.size(), std::move(h), expectedRetx, {});
                break;
            }
            case FRAME_FORMAT_VP9: {
                h.codec = webrtc::VideoCodecType::kVideoCodecVP9;
                auto& vp9Header = h.video_type_header.emplace<webrtc::RTPVideoHeaderVP9>();
                vp9Header.InitRTPVideoHeaderVP9();
                vp9Header.inter_pic_predicted = !frame.additionalInfo.video.isKeyFrame;
                m_senderVideo->SendVideo(
                    VP9_90000_PT, webrtc::kVideoCodecVP9, timeStamp, captureTime,
                    rawPayload, rawPayload.size(), std::move(h), expectedRetx, {});
                break;
            }
            case FRAME_FORMAT_H264: {
                const auto filtered = filterAudAndSei(rawPayload, m_filteredPayload);
                h.codec = webrtc::VideoCodecType::kVideoCodecH264;
                h.video_type_header.emplace<webrtc::RTPVideoHeaderH264>();
                m_senderVideo->SendVideo(
                    H264_90000_PT, webrtc::kVideoCodecH264, timeStamp, captureTime,
                    filtered, filtered.size(), std::move(h), expectedRetx, {});
                break;
            }
            case FRAME_FORMAT_H265: {
                h.codec = webrtc::VideoCodecType::kVideoCodecH265;
                m_senderVideo->SendVideo(
                    H265_90000_PT, webrtc::kVideoCodecH265, timeStamp, captureTime,
                    rawPayload, rawPayload.size(), std::move(h), expectedRetx, {});
                break;
            }
            case FRAME_FORMAT_AV1: {
                h.codec = webrtc::VideoCodecType::kVideoCodecAV1;
                m_senderVideo->SendVideo(
                    AV1_90000_PT, webrtc::kVideoCodecAV1, timeStamp, captureTime,
                    rawPayload, rawPayload.size(), std::move(h), expectedRetx, {});
                break;
            }
            default:
                break;
        }
    });
}

int VideoSendAdapterImpl::onRtcpData(const char* data, int len)
{
    if (!data || len <= 0) {
        return 0;
    }
    int handled = 0;
    runSyncOnQueue(m_owner ? m_owner->taskQueue() : nullptr, [&]() {
        std::shared_lock<std::shared_mutex> lock(m_rtpRtcpMutex);
        if (m_rtpRtcp) {
            m_rtpRtcp->IncomingRtcpPacket(
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(len)));
            handled = len;
        }
    });
    return handled;
}

bool VideoSendAdapterImpl::SendRtp(std::span<const uint8_t> packet,
                                   const webrtc::PacketOptions& options)
{
    if (m_transportControllerSend && options.packet_id != -1) {
        webrtc::SentPacketInfo sentPacket;
        sentPacket.packet_id = options.packet_id;
        sentPacket.send_time_ms = m_clock->TimeInMilliseconds();
        sentPacket.info.included_in_feedback = options.included_in_feedback;
        sentPacket.info.included_in_allocation = options.included_in_allocation;
        sentPacket.info.packet_size_bytes = packet.size();
        sentPacket.info.packet_type = webrtc::PacketType::kData;
        m_transportControllerSend->OnSentPacket(sentPacket);
    }
    if (m_rtpListener) {
        m_rtpListener->onAdapterData(
            reinterpret_cast<char*>(const_cast<uint8_t*>(packet.data())),
            static_cast<int>(packet.size()));
        return true;
    }
    return false;
}

bool VideoSendAdapterImpl::SendRtcp(std::span<const uint8_t> packet,
                                    const webrtc::PacketOptions& /*options*/)
{
    if (packet.size() < sizeof(RTCPHeader)) {
        return false;
    }
    const auto* chead = reinterpret_cast<const RTCPHeader*>(packet.data());
    if (chead->getPacketType() == RTCP_Sender_PT && m_rtpListener) {
        m_rtpListener->onAdapterData(
            reinterpret_cast<char*>(const_cast<uint8_t*>(packet.data())),
            static_cast<int>(packet.size()));
        return true;
    }
    return false;
}

void VideoSendAdapterImpl::OnReceivedIntraFrameRequest(uint32_t /*ssrc*/)
{
    RTC_DLOG(LS_INFO) << "OnReceivedIntraFrameRequest";
    if (m_feedbackListener) {
        FeedbackMsg feedback(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
        m_feedbackListener->onFeedback(feedback);
    }
}

void VideoSendAdapterImpl::Notify(uint32_t total_bitrate_bps,
                                  uint32_t retransmit_bitrate_bps,
                                  uint32_t ssrc)
{
    if (m_ssrc != ssrc) {
        return;
    }
    bool notify = false;
    bool adjustBitrate = false;
    {
        std::lock_guard<std::mutex> lock(m_statsMutex);
        double diff = std::abs(static_cast<double>(m_stats.total_bitrate_bps) -
                               static_cast<double>(total_bitrate_bps));
        if (m_stats.total_bitrate_bps > 0) {
            diff /= static_cast<double>(m_stats.total_bitrate_bps);
        }
        if (diff > kBitrateNotifyDiffer) {
            m_stats.total_bitrate_bps = total_bitrate_bps;
            m_stats.retransmit_bitrate_bps = retransmit_bitrate_bps;
            adjustBitrate = (m_stats.estimated_bandwidth > 0);
            notify = true;
        }
    }
    if (notify && m_bitrateObserver) {
        m_bitrateObserver->notifyBitrate(
            total_bitrate_bps, retransmit_bitrate_bps, adjustBitrate, m_ssrc);
    }
}

VideoSendAdapter::Stats VideoSendAdapterImpl::getStats()
{
    const uint32_t bw = m_owner ? m_owner->estimatedBandwidth(m_ssrc) : 0;
    std::lock_guard<std::mutex> lock(m_statsMutex);
    m_stats.estimated_bandwidth = bw;
    return m_stats;
}

} // namespace rtc_adapter

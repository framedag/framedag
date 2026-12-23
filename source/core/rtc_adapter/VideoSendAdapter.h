// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef RTC_ADAPTER_VIDEO_SEND_ADAPTER_
#define RTC_ADAPTER_VIDEO_SEND_ADAPTER_

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <mutex>
#include <shared_mutex>
#include <vector>

#include <AdapterInternalDefinitions.h>
#include <RtcAdapter.h>

#include <api/transport/network_control.h>
#include <modules/rtp_rtcp/include/rtp_rtcp_defines.h>
#include <modules/rtp_rtcp/source/rtp_rtcp_impl2.h>
#include <modules/rtp_rtcp/source/rtp_sender_video.h>
#include <rtc_base/rate_limiter.h>

namespace rtc_adapter {

class VideoSendAdapterImpl final : public VideoSendAdapter,
                                   public webrtc::Transport,
                                   public webrtc::RtcpIntraFrameObserver,
                                   public webrtc::BitrateStatisticsObserver {
public:
    class SendBitrateObserver {
    public:
        virtual ~SendBitrateObserver() = default;
        virtual void notifyBitrate(uint32_t total_bitrate_bps,
                                   uint32_t retransmit_bitrate_bps,
                                   bool adjustable,
                                   uint32_t ssrc) = 0;
    };

    VideoSendAdapterImpl(CallOwner* owner,
                         const RtcAdapter::Config& config,
                         SendBitrateObserver* bitrateObserver);
    ~VideoSendAdapterImpl() override;

    VideoSendAdapterImpl(const VideoSendAdapterImpl&) = delete;
    VideoSendAdapterImpl& operator=(const VideoSendAdapterImpl&) = delete;

    // Implement VideoSendAdapter
    void onFrame(const framedag_base::Frame&) override;
    int onRtcpData(const char* data, int len) override;
    void reset() override;
    uint32_t ssrc() override { return m_ssrc; }
    VideoSendAdapter::Stats getStats() override;

    // Implement webrtc::Transport
    bool SendRtp(std::span<const uint8_t> packet,
                 const webrtc::PacketOptions& options) override;
    bool SendRtcp(std::span<const uint8_t> packet,
                  const webrtc::PacketOptions& options) override;

    // Implement webrtc::RtcpIntraFrameObserver
    void OnReceivedIntraFrameRequest(uint32_t ssrc) override;

    // Implement webrtc::BitrateStatisticsObserver
    void Notify(uint32_t total_bitrate_bps,
                uint32_t retransmit_bitrate_bps,
                uint32_t ssrc) override;

private:
    bool init();

    RtcAdapter::Config m_config;
    std::atomic<bool> m_keyFrameArrived{false};
    std::unique_ptr<webrtc::RateLimiter> m_retransmissionRateLimiter;
    std::unique_ptr<webrtc::ModuleRtpRtcpImpl2> m_rtpRtcp;
    std::shared_mutex m_rtpRtcpMutex;

    framedag_base::FrameFormat m_frameFormat = framedag_base::FRAME_FORMAT_UNKNOWN;
    uint16_t m_frameWidth = 0;
    uint16_t m_frameHeight = 0;
    uint32_t m_ssrc = 0;

    webrtc::Clock* m_clock = nullptr;
    int64_t m_timeStampOffset = 0;

    std::unique_ptr<webrtc::RTPSenderVideo> m_senderVideo;
    CallOwner* m_owner = nullptr;
    std::shared_ptr<webrtc::RtpTransportControllerSendInterface> m_transportControllerSend;
    mutable std::mutex m_statsMutex;
    VideoSendAdapter::Stats m_stats{};
    SendBitrateObserver* m_bitrateObserver = nullptr;

    std::vector<uint8_t> m_filteredPayload;

    // Listeners
    AdapterFeedbackListener* m_feedbackListener = nullptr;
    AdapterDataListener* m_rtpListener = nullptr;
    AdapterStatsListener* m_statsListener = nullptr;
};

} // namespace rtc_adapter

#endif /* RTC_ADAPTER_VIDEO_SEND_ADAPTER_ */

// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef RTC_ADAPTER_AUDIO_SEND_ADAPTER_
#define RTC_ADAPTER_AUDIO_SEND_ADAPTER_

#include <cstdint>
#include <memory>
#include <span>
#include <shared_mutex>
#include <string>
#include <vector>

#include <AdapterInternalDefinitions.h>
#include <RtcAdapter.h>

#include <modules/rtp_rtcp/include/rtp_header_extension_map.h>
#include <modules/rtp_rtcp/source/rtp_rtcp_impl2.h>
#include <modules/rtp_rtcp/source/rtp_sender_audio.h>

namespace rtc_adapter {

class AudioSendAdapterImpl final : public AudioSendAdapter,
                                   public webrtc::Transport {
public:
    AudioSendAdapterImpl(CallOwner* owner, const RtcAdapter::Config& config);
    ~AudioSendAdapterImpl() override;

    AudioSendAdapterImpl(const AudioSendAdapterImpl&) = delete;
    AudioSendAdapterImpl& operator=(const AudioSendAdapterImpl&) = delete;

    // Implement AudioSendAdapter
    void onFrame(const framedag_base::Frame&) override;
    int onRtcpData(const char* data, int len) override;
    uint32_t ssrc() override { return m_ssrc; }

    // Implement webrtc::Transport
    bool SendRtp(std::span<const uint8_t> packet,
                 const webrtc::PacketOptions& options) override;
    bool SendRtcp(std::span<const uint8_t> packet,
                  const webrtc::PacketOptions& options) override;

private:
    bool init();
    bool setSendCodec(framedag_base::FrameFormat format);
    void updateSeqNo(uint8_t* rtp, size_t len);

    CallOwner* m_owner = nullptr;
    std::shared_mutex m_rtpRtcpMutex;
    std::unique_ptr<webrtc::ModuleRtpRtcpImpl2> m_rtpRtcp;

    framedag_base::FrameFormat m_frameFormat = framedag_base::FRAME_FORMAT_UNKNOWN;
    bool m_hasOriginSeqNo = false;
    uint16_t m_lastOriginSeqNo = 0;
    uint16_t m_seqNo = 0;
    uint32_t m_ssrc = 0;

    webrtc::Clock* m_clock = nullptr;
    std::unique_ptr<webrtc::RTPSenderAudio> m_senderAudio;

    RtcAdapter::Config m_config;
    AdapterDataListener* m_rtpListener = nullptr;
    webrtc::RtpHeaderExtensionMap m_extensions;
    std::string m_mid;
    std::vector<uint8_t> m_rtpScratch;
};

} // namespace rtc_adapter

#endif /* RTC_ADAPTER_AUDIO_SEND_ADAPTER_ */

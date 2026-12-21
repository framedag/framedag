// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "AudioSendAdapter.h"

#include <arpa/inet.h>
#include <mutex>
#include <span>

#include <api/rtp_parameters.h>
#include <modules/rtp_rtcp/source/rtp_header_extensions.h>
#include <modules/rtp_rtcp/source/rtp_packet.h>
#include <rtc_base/logging.h>
#include <rtputils.h>

using namespace owt_base;

namespace rtc_adapter {

namespace {

constexpr uint16_t kSeqNoStep = 10;

struct AudioCodecEntry {
    FrameFormat format;
    int pltype;
    const char* name;
    int plfreq;
    size_t channels;
};

constexpr AudioCodecEntry kAudioCodecs[] = {
    {FRAME_FORMAT_PCMU, PCMU_8000_PT, "PCMU", 8000, 1},
    {FRAME_FORMAT_PCMA, PCMA_8000_PT, "PCMA", 8000, 1},
    {FRAME_FORMAT_ISAC16, ISAC_16000_PT, "ISAC", 16000, 1},
    {FRAME_FORMAT_ISAC32, ISAC_32000_PT, "ISAC", 32000, 1},
    {FRAME_FORMAT_OPUS, OPUS_48000_PT, "opus", 48000, 2},
    {FRAME_FORMAT_PCM_48000_2, L16_48000_PT, "L16", 48000, 2},
    {FRAME_FORMAT_ILBC, ILBC_8000_PT, "ILBC", 8000, 1},
    {FRAME_FORMAT_G722_16000_1, G722_16000_1_PT, "G722", 16000, 1},
    {FRAME_FORMAT_G722_16000_2, G722_16000_2_PT, "G722", 16000, 2},
};

const AudioCodecEntry* lookupAudioCodec(FrameFormat format)
{
    for (const auto& entry : kAudioCodecs) {
        if (entry.format == format) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace

AudioSendAdapterImpl::AudioSendAdapterImpl(CallOwner* owner, const RtcAdapter::Config& config)
    : m_owner(owner)
    , m_config(config)
    , m_rtpListener(config.rtp_listener)
{
    m_ssrc = LocalSsrcGenerator::instance().create();
    init();
}

AudioSendAdapterImpl::~AudioSendAdapterImpl()
{
    runSyncOnQueue(m_owner ? m_owner->taskQueue() : nullptr, [this]() {
        std::unique_lock<std::shared_mutex> lock(m_rtpRtcpMutex);
        m_senderAudio.reset();
        m_rtpRtcp.reset();
    });
    LocalSsrcGenerator::instance().release(m_ssrc);
}

int AudioSendAdapterImpl::onRtcpData(const char* data, int len)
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

void AudioSendAdapterImpl::onFrame(const Frame& frame)
{
    if (!frame.payload || frame.length == 0) {
        return;
    }

    if (frame.format != m_frameFormat) {
        m_frameFormat = frame.format;
        setSendCodec(m_frameFormat);
    }

    if (frame.additionalInfo.audio.isRtpPacket) {
        updateSeqNo(frame.payload);
        if (m_rtpListener) {
            if (!m_mid.empty()) {
                webrtc::RtpPacket packet(&m_extensions);
                packet.Parse(frame.payload, frame.length);
                if (!packet.SetExtension<webrtc::RtpMid>(m_mid)) {
                    packet.RemoveExtension(webrtc::kRtpExtensionMid);
                }
                m_rtpListener->onAdapterData(
                    reinterpret_cast<char*>(const_cast<uint8_t*>(packet.data())),
                    static_cast<int>(packet.size()));
            } else {
                m_rtpListener->onAdapterData(
                    reinterpret_cast<char*>(frame.payload),
                    static_cast<int>(frame.length));
            }
        }
        return;
    }

    const AudioCodecEntry* codec = lookupAudioCodec(frame.format);
    if (!codec) {
        return;
    }

    runSyncOnQueue(m_owner ? m_owner->taskQueue() : nullptr, [&]() {
        std::shared_lock<std::shared_mutex> lock(m_rtpRtcpMutex);
        if (!m_rtpRtcp || !m_senderAudio) {
            return;
        }
        if (m_rtpRtcp->OnSendingRtpFrame(frame.timeStamp, -1, codec->pltype, false)) {
            const uint32_t rtpTimestamp = frame.timeStamp + m_rtpRtcp->StartTimestamp();
            webrtc::RTPSenderAudio::RtpAudioFrame audioFrame;
            audioFrame.type = webrtc::AudioFrameType::kAudioFrameSpeech;
            audioFrame.payload = std::span<const uint8_t>(frame.payload, frame.length);
            audioFrame.payload_id = codec->pltype;
            audioFrame.rtp_timestamp = rtpTimestamp;
            audioFrame.capture_time = m_clock->CurrentTime();
            if (!m_senderAudio->SendAudio(audioFrame)) {
                RTC_DLOG(LS_ERROR) << "AudioSendAdapter failed to send audio frame";
            }
        }
    });
}

bool AudioSendAdapterImpl::init()
{
    runSyncOnQueue(m_owner->taskQueue(), [this]() {
        m_clock = &m_owner->env().clock();

        webrtc::RtpRtcpInterface::Configuration configuration;
        configuration.audio = true;
        configuration.receiver_only = false;
        configuration.outgoing_transport = this;
        configuration.local_media_ssrc = m_ssrc;
        configuration.rtcp_mode = webrtc::RtcpMode::kReducedSize;

        if (m_config.mid_ext) {
            m_config.mid[sizeof(m_config.mid) - 1] = '\0';
            m_mid = std::string(m_config.mid);
            configuration.mid = m_mid;
        }

        m_rtpRtcp = webrtc::ModuleRtpRtcpImpl2::CreateSendModule(m_owner->env(), configuration);
        m_rtpRtcp->SetSendingStatus(true);
        m_rtpRtcp->SetSendingMediaStatus(true);
        m_rtpRtcp->SetRTCPStatus(webrtc::RtcpMode::kReducedSize);
        m_rtpRtcp->SetStorePacketsStatus(true, 600);

        if (m_config.mid_ext) {
            m_rtpRtcp->RegisterRtpHeaderExtension(
                webrtc::RtpExtension::kMidUri,
                webrtc::RtpHeaderExtensionId(m_config.mid_ext));
            m_extensions.Register<webrtc::RtpMid>(
                webrtc::RtpHeaderExtensionId(m_config.mid_ext));
        }

        m_senderAudio = std::make_unique<webrtc::RTPSenderAudio>(m_clock, m_rtpRtcp->RtpSender());
    });
    return true;
}

bool AudioSendAdapterImpl::setSendCodec(FrameFormat format)
{
    const AudioCodecEntry* codec = lookupAudioCodec(format);
    if (!codec) {
        return false;
    }
    runSyncOnQueue(m_owner ? m_owner->taskQueue() : nullptr, [&]() {
        std::shared_lock<std::shared_mutex> lock(m_rtpRtcpMutex);
        m_rtpRtcp->RegisterSendPayloadFrequency(codec->pltype, codec->plfreq);
        m_senderAudio->RegisterAudioPayload(codec->name, codec->pltype, codec->plfreq, codec->channels, 0);
    });
    return true;
}

bool AudioSendAdapterImpl::SendRtp(std::span<const uint8_t> packet,
                                   const webrtc::PacketOptions& /*options*/)
{
    if (m_rtpListener) {
        m_rtpListener->onAdapterData(
            reinterpret_cast<char*>(const_cast<uint8_t*>(packet.data())),
            static_cast<int>(packet.size()));
        return true;
    }
    return false;
}

bool AudioSendAdapterImpl::SendRtcp(std::span<const uint8_t> packet,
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

void AudioSendAdapterImpl::updateSeqNo(uint8_t* rtp)
{
    uint16_t originSeqNo = *reinterpret_cast<uint16_t*>(&rtp[2]);
    if (!((m_lastOriginSeqNo == m_seqNo) && (m_seqNo == 0))) {
        uint16_t step = (originSeqNo < m_lastOriginSeqNo)
            ? static_cast<uint16_t>(UINT16_MAX - m_lastOriginSeqNo + originSeqNo + 1)
            : static_cast<uint16_t>(originSeqNo - m_lastOriginSeqNo);
        if ((step == 1) || (step > kSeqNoStep)) {
            m_seqNo += 1;
        } else {
            m_seqNo += step;
        }
    }
    m_lastOriginSeqNo = originSeqNo;
    *reinterpret_cast<uint16_t*>(&rtp[2]) = htons(m_seqNo);
}

} // namespace rtc_adapter

// Copyright (C) <2020> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef RTC_ADAPTER_VIDEO_RECEIVE_ADAPTER_
#define RTC_ADAPTER_VIDEO_RECEIVE_ADAPTER_

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <AdapterInternalDefinitions.h>
#include <RtcAdapter.h>

#include <api/video_codecs/video_codec.h>
#include <api/video_codecs/video_decoder.h>
#include <api/video_codecs/video_decoder_factory.h>
#include <call/call.h>
#include <call/video_receive_stream.h>
#include <modules/rtp_rtcp/include/rtp_header_extension_map.h>

namespace rtc_adapter {

class VideoReceiveAdapterImpl final : public VideoReceiveAdapter,
                                      public webrtc::VideoSinkInterface<webrtc::VideoFrame>,
                                      public webrtc::VideoDecoderFactory,
                                      public webrtc::Transport {
public:
    VideoReceiveAdapterImpl(CallOwner* owner, const RtcAdapter::Config& config);
    ~VideoReceiveAdapterImpl() override;

    VideoReceiveAdapterImpl(const VideoReceiveAdapterImpl&) = delete;
    VideoReceiveAdapterImpl& operator=(const VideoReceiveAdapterImpl&) = delete;

    // Implement VideoReceiveAdapter
    int onRtpData(char* data, int len) override;
    void requestKeyFrame() override;
    void setPreferredLayers(int spatialId, int temporalId) override;

    // Implement webrtc::VideoSinkInterface<webrtc::VideoFrame>
    void OnFrame(const webrtc::VideoFrame& video_frame) override;

    // Implement webrtc::VideoDecoderFactory
    std::vector<webrtc::SdpVideoFormat> GetSupportedFormats() const override;
    std::unique_ptr<webrtc::VideoDecoder> Create(
        const webrtc::Environment& env,
        const webrtc::SdpVideoFormat& format) override;

    // Implement webrtc::Transport
    bool SendRtp(std::span<const uint8_t> packet,
                 const webrtc::PacketOptions& options) override;
    bool SendRtcp(std::span<const uint8_t> packet,
                  const webrtc::PacketOptions& options) override;

private:
    class AdapterDecoder final : public webrtc::VideoDecoder {
    public:
        explicit AdapterDecoder(VideoReceiveAdapterImpl* parent)
            : m_parent(parent)
        {
        }

        bool Configure(const Settings& settings) override;
        int32_t Decode(const webrtc::EncodedImage& input,
                       int64_t render_time_ms) override;
        int32_t RegisterDecodeCompleteCallback(
            webrtc::DecodedImageCallback* callback) override { return 0; }
        int32_t Release() override { return 0; }
        DecoderInfo GetDecoderInfo() const override
        {
            DecoderInfo info;
            info.implementation_name = "FrameDAGAdapterDecoder";
            info.is_hardware_accelerated = false;
            return info;
        }

    private:
        VideoReceiveAdapterImpl* m_parent;
        webrtc::VideoCodecType m_codec = webrtc::VideoCodecType::kVideoCodecGeneric;
        uint16_t m_width = 0;
        uint16_t m_height = 0;
        std::vector<uint8_t> m_frameBuffer;
    };

    void CreateReceiveVideo();

    std::shared_ptr<webrtc::Call> call()
    {
        return m_owner ? m_owner->call() : nullptr;
    }
    webrtc::TaskQueueBase* taskQueue()
    {
        return m_owner ? m_owner->taskQueue() : nullptr;
    }

    RtcAdapter::Config m_config;
    framedag_base::FrameFormat m_format = framedag_base::FRAME_FORMAT_UNKNOWN;
    uint16_t m_width = 0;
    uint16_t m_height = 0;

    AdapterFrameListener* m_frameListener = nullptr;
    AdapterDataListener* m_rtcpListener = nullptr;
    AdapterStatsListener* m_statsListener = nullptr;

    std::shared_ptr<std::atomic<bool>> m_alive;
    std::atomic<bool> m_isWaitingKeyFrame{false};
    CallOwner* m_owner = nullptr;

    webrtc::RtpHeaderExtensionMap m_extensions;
    webrtc::VideoReceiveStreamInterface* m_videoRecvStream = nullptr;
    std::atomic<int> m_preferredSpatialId{-1};
    std::atomic<int> m_preferredTemporalId{-1};
};

} // namespace rtc_adapter

#endif /* RTC_ADAPTER_VIDEO_RECEIVE_ADAPTER_ */

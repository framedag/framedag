// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_VIDEO_MIXER_ENGINE_H_
#define FRAMEDAG_VIDEO_MIXER_ENGINE_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <FFmpegFrameDecoder.h>
#include <FFmpegFrameEncoder.h>
#include <MediaFrameMulticaster.h>
#include <MediaFramePipeline.h>
#include <logger.h>

#include "SoftVideoCompositor.h"
#include "VideoLayoutEngine.h"

namespace framedag_video {

[[nodiscard]] std::vector<std::string> supportedVideoDecodeCodecs();
[[nodiscard]] std::vector<std::string> supportedVideoEncodeCodecs();
[[nodiscard]] framedag_base::FrameFormat parseVideoCodec(std::string_view codec);
[[nodiscard]] uint32_t parseBitrateKbps(std::string_view bitrateSpec,
                          uint32_t width,
                          uint32_t height,
                          uint32_t framerate);

using LayoutChangeCallback =
    std::function<void(const framedag::video_agent::VideoLayoutChangeData&)>;

struct VideoMixerInitParams {
    std::string owner;
    std::string label;
    std::string domain;
    int maxInput = 16;
    uint32_t width = 640;
    uint32_t height = 480;
    uint32_t framerate = 30;
    uint32_t keyFrameInterval = 2;
    RgbColor bgColor{0, 0, 0};
    FitPolicy fitPolicy = FitPolicy::Crop;
    std::vector<std::vector<RegionSpec>> layoutTemplates;
};

struct GenerateOutputParams {
    std::string codec = "vp8";
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t framerate = 0;
    uint32_t bitrateKbps = 0;
    uint32_t keyFrameInterval = 0;
};

struct GeneratedOutput {
    std::string streamId;
    GenerateOutputParams resolved;
};

class VideoInputNode final : public framedag_base::FrameDestination {
    DECLARE_LOGGER();

public:
    using DecodedFrameCallback =
        std::function<void(const std::string& streamId,
                           std::shared_ptr<framedag_base::I420Buffer> buffer)>;

    VideoInputNode(std::string streamId,
                   std::string codec,
                   DecodedFrameCallback onDecoded);
    ~VideoInputNode() override;

    [[nodiscard]] const std::string& streamId() const noexcept { return m_streamId; }
    [[nodiscard]] const std::string& codec() const noexcept { return m_codec; }

    void setActive(bool active);
    [[nodiscard]] bool isActive() const noexcept { return m_active.load(std::memory_order_acquire); }

    void requestKeyFrameUpstream();

    // FrameDestination
    void onFrame(const framedag_base::Frame& frame) override;

private:
    class DecodedSink final : public framedag_base::FrameDestination {
    public:
        explicit DecodedSink(VideoInputNode* parent) : m_parent(parent) {}
        void onFrame(const framedag_base::Frame& frame) override;
    private:
        VideoInputNode* m_parent;
    };

    std::string m_streamId;
    std::string m_codec;
    DecodedFrameCallback m_onDecoded;
    std::atomic<bool> m_active{true};

    std::mutex m_mutex;
    std::unique_ptr<framedag_base::FFmpegFrameDecoder> m_decoder;
    framedag_base::FrameFormat m_decoderFormat = framedag_base::FRAME_FORMAT_UNKNOWN;
    std::unique_ptr<DecodedSink> m_decodedSink;
};

class OutputFeedbackProxy final : public framedag_base::MediaFrameMulticaster {
public:
    OutputFeedbackProxy(std::shared_ptr<framedag_base::FFmpegFrameEncoder> encoder,
                        int32_t encoderStreamId);
    ~OutputFeedbackProxy() override = default;

    void onFeedback(const framedag_base::FeedbackMsg& msg) override;

    void setEncoderStreamId(int32_t id) { m_encoderStreamId.store(id, std::memory_order_release); }
    [[nodiscard]] int32_t encoderStreamId() const noexcept { return m_encoderStreamId.load(std::memory_order_acquire); }
    [[nodiscard]] framedag_base::FFmpegFrameEncoder* encoder() const noexcept { return m_encoder.get(); }

private:
    std::shared_ptr<framedag_base::FFmpegFrameEncoder> m_encoder;
    std::atomic<int32_t> m_encoderStreamId;
};

class VideoMixerEngine {
    DECLARE_LOGGER();

public:
    VideoMixerEngine();
    ~VideoMixerEngine();

    VideoMixerEngine(const VideoMixerEngine&) = delete;
    VideoMixerEngine& operator=(const VideoMixerEngine&) = delete;
    VideoMixerEngine(VideoMixerEngine&&) = delete;
    VideoMixerEngine& operator=(VideoMixerEngine&&) = delete;

    [[nodiscard]] bool init(const VideoMixerInitParams& params, LayoutChangeCallback layoutCb = nullptr);
    void deinit();

    void start();
    void stop();

    std::shared_ptr<VideoInputNode> addInput(const std::string& streamId,
                                             const std::string& codec);
    std::shared_ptr<VideoInputNode> getInput(const std::string& streamId);
    bool removeInput(const std::string& streamId);
    bool setInputActive(const std::string& streamId, bool active);

    std::optional<std::string> getRegion(const std::string& streamId) const;
    bool setRegion(const std::string& streamId, const std::string& regionId);
    bool setPrimary(const std::string& streamId);
    framedag::video_agent::VideoLayoutChangeData setLayout(
        const framedag::video_agent::LayoutData& layoutData);

    std::optional<GeneratedOutput> generateOutput(const GenerateOutputParams& params,
                                                  const std::string& preferredId = "");
    bool degenerateOutput(const std::string& streamId);
    bool forceKeyFrame(const std::string& streamId);
    framedag_base::FrameSource* getOutputSource(const std::string& streamId);

    [[nodiscard]] SoftVideoCompositor* compositor() noexcept { return m_compositor.get(); }

private:
    struct OutputEntry {
        std::string streamId;
        framedag_base::FrameFormat format = framedag_base::FRAME_FORMAT_VP8;
        int32_t encoderStreamId = -1;
        std::shared_ptr<OutputFeedbackProxy> proxy;
    };

    void notifyLayoutChanged(const framedag::video_agent::VideoLayoutChangeData& data,
                             const LayoutChangeCallback& cb);

    VideoMixerInitParams m_params;
    LayoutChangeCallback m_layoutCb;
    std::unique_ptr<SoftVideoCompositor> m_compositor;

    mutable std::mutex m_mutex;
    VideoLayoutEngine m_layoutEngine;
    std::unordered_map<std::string, std::shared_ptr<VideoInputNode>> m_inputs;
    std::map<framedag_base::FrameFormat, std::shared_ptr<framedag_base::FFmpegFrameEncoder>> m_encoders;
    std::unordered_map<std::string, OutputEntry> m_outputs;
    uint64_t m_nextOutputId = 1;
};

} // namespace framedag_video

#endif // FRAMEDAG_VIDEO_MIXER_ENGINE_H_

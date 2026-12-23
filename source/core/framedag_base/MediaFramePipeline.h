// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef MediaFramePipeline_h
#define MediaFramePipeline_h

#include "MediaFrameDefs.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace framedag_base {

[[nodiscard]] constexpr FrameFormat getFormat(std::string_view codec) noexcept
{
    if (codec == "vp8") return FRAME_FORMAT_VP8;
    if (codec == "h264") return FRAME_FORMAT_H264;
    if (codec == "vp9") return FRAME_FORMAT_VP9;
    if (codec == "h265") return FRAME_FORMAT_H265;
    if (codec == "av1") return FRAME_FORMAT_AV1;
    if (codec == "pcm_48000_2" || codec == "pcm_raw") return FRAME_FORMAT_PCM_48000_2;
    if (codec == "pcmu") return FRAME_FORMAT_PCMU;
    if (codec == "pcma") return FRAME_FORMAT_PCMA;
    if (codec == "isac_16000") return FRAME_FORMAT_ISAC16;
    if (codec == "isac_32000") return FRAME_FORMAT_ISAC32;
    if (codec == "ilbc") return FRAME_FORMAT_ILBC;
    if (codec == "g722_16000_1") return FRAME_FORMAT_G722_16000_1;
    if (codec == "g722_16000_2") return FRAME_FORMAT_G722_16000_2;
    if (codec == "opus" || codec == "opus_48000_2") return FRAME_FORMAT_OPUS;
    if (codec.starts_with("aac")) {
        return codec == "aac_48000_2" ? FRAME_FORMAT_AAC_48000_2 : FRAME_FORMAT_AAC;
    }
    if (codec.starts_with("ac3")) return FRAME_FORMAT_AC3;
    if (codec.starts_with("nellymoser")) return FRAME_FORMAT_NELLYMOSER;
    return FRAME_FORMAT_UNKNOWN;
}

class FrameDestination;

class FrameSource {
public:
    FrameSource() = default;
    virtual ~FrameSource();

    FrameSource(const FrameSource&) = delete;
    FrameSource& operator=(const FrameSource&) = delete;
    FrameSource(FrameSource&&) = delete;
    FrameSource& operator=(FrameSource&&) = delete;

    virtual void onFeedback(const FeedbackMsg&) {}

    virtual void addAudioDestination(FrameDestination*);
    virtual void removeAudioDestination(FrameDestination*);

    virtual void addVideoDestination(FrameDestination*);
    virtual void removeVideoDestination(FrameDestination*);

    virtual void addDataDestination(FrameDestination*);
    virtual void removeDataDestination(FrameDestination*);

protected:
    void deliverFrame(const Frame&);
    void deliverMetaData(const MetaData&);

private:
    std::vector<FrameDestination*> m_audio_dests;
    std::recursive_mutex m_audio_dests_mutex;
    std::vector<FrameDestination*> m_video_dests;
    std::recursive_mutex m_video_dests_mutex;
    std::vector<FrameDestination*> m_data_dests;
    std::recursive_mutex m_data_dests_mutex;
};

class FrameDestination {
public:
    FrameDestination() = default;
    virtual ~FrameDestination();

    FrameDestination(const FrameDestination&) = delete;
    FrameDestination& operator=(const FrameDestination&) = delete;
    FrameDestination(FrameDestination&&) = delete;
    FrameDestination& operator=(FrameDestination&&) = delete;

    virtual void onFrame(const Frame&) = 0;
    virtual void onMetaData(const MetaData&) {}
    virtual void onVideoSourceChanged() {}

    void setAudioSource(FrameSource*);
    void unsetAudioSource(FrameSource* expected = nullptr);

    void setVideoSource(FrameSource*);
    void unsetVideoSource(FrameSource* expected = nullptr);

    void setDataSource(FrameSource*);
    void unsetDataSource(FrameSource* expected = nullptr);

    [[nodiscard]] bool hasAudioSource() const noexcept
    {
        return m_audio_src.load(std::memory_order_acquire) != nullptr;
    }
    [[nodiscard]] bool hasVideoSource() const noexcept
    {
        return m_video_src.load(std::memory_order_acquire) != nullptr;
    }
    [[nodiscard]] bool hasDataSource() const noexcept
    {
        return m_data_src.load(std::memory_order_acquire) != nullptr;
    }

protected:
    void deliverFeedbackMsg(const FeedbackMsg& msg);

private:
    std::atomic<FrameSource*> m_audio_src{nullptr};
    std::atomic<FrameSource*> m_video_src{nullptr};
    std::atomic<FrameSource*> m_data_src{nullptr};
};

class VideoFrameDecoder : public FrameSource, public FrameDestination {
public:
    ~VideoFrameDecoder() override = default;
    virtual bool init(FrameFormat) = 0;
};

class VideoFrameProcesser : public FrameSource, public FrameDestination {
public:
    ~VideoFrameProcesser() override = default;
    virtual bool init(FrameFormat format, uint32_t width, uint32_t height, uint32_t frameRate) = 0;
    virtual void drawText(const std::string& textSpec) = 0;
    virtual void clearText() = 0;
};

using VideoFrameProcessor = VideoFrameProcesser;

class VideoFrameAnalyzer : public FrameSource, public FrameDestination {
public:
    ~VideoFrameAnalyzer() override = default;
    virtual bool init(FrameFormat format, uint32_t width, uint32_t height, uint32_t frameRate, const std::string& pluginName) = 0;
};

class VideoFrameEncoder : public FrameDestination {
public:
    ~VideoFrameEncoder() override = default;

    virtual FrameFormat getInputFormat() = 0;

    virtual bool canSimulcast(FrameFormat, uint32_t width, uint32_t height) = 0;
    virtual bool isIdle() = 0;
    virtual int32_t generateStream(uint32_t width, uint32_t height, uint32_t frameRate, uint32_t bitrateKbps, uint32_t keyFrameIntervalSeconds, FrameDestination*) = 0;
    virtual void degenerateStream(int32_t streamId) = 0;
    virtual void setBitrate(unsigned short kbps, int32_t streamId) = 0;
    virtual void requestKeyFrame(int32_t streamId) = 0;
};

} // namespace framedag_base

#endif /* MediaFramePipeline_h */

// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef MediaFramePipeline_h
#define MediaFramePipeline_h

#include "MediaFrameDefs.h"

#include <list>
#include <map>
#include <shared_mutex>
#include <stdint.h>
#include <string>

namespace owt_base {

inline FrameFormat getFormat(const std::string& codec) {
    if (codec == "vp8") {
        return owt_base::FRAME_FORMAT_VP8;
    } else if (codec == "h264") {
        return owt_base::FRAME_FORMAT_H264;
    } else if (codec == "vp9") {
        return owt_base::FRAME_FORMAT_VP9;
    } else if (codec == "h265") {
        return owt_base::FRAME_FORMAT_H265;
    } else if (codec == "av1") {
        return owt_base::FRAME_FORMAT_AV1;
    } else if (codec == "pcm_48000_2" || codec == "pcm_raw") {
        return owt_base::FRAME_FORMAT_PCM_48000_2;
    } else if (codec == "pcmu") {
        return owt_base::FRAME_FORMAT_PCMU;
    } else if (codec == "pcma") {
        return owt_base::FRAME_FORMAT_PCMA;
    } else if (codec == "isac_16000") {
        return owt_base::FRAME_FORMAT_ISAC16;
    } else if (codec == "isac_32000") {
        return owt_base::FRAME_FORMAT_ISAC32;
    } else if (codec == "ilbc") {
        return owt_base::FRAME_FORMAT_ILBC;
    } else if (codec == "g722_16000_1") {
        return owt_base::FRAME_FORMAT_G722_16000_1;
    } else if (codec == "g722_16000_2") {
        return owt_base::FRAME_FORMAT_G722_16000_2;
    } else if (codec == "opus_48000_2") {
        return owt_base::FRAME_FORMAT_OPUS;
    } else if (codec.compare(0, 3, "aac") == 0) {
        if (codec == "aac_48000_2")
            return owt_base::FRAME_FORMAT_AAC_48000_2;
        else
            return owt_base::FRAME_FORMAT_AAC;
    } else if (codec.compare(0, 3, "ac3") == 0) {
        return owt_base::FRAME_FORMAT_AC3;
    } else if (codec.compare(0, 10, "nellymoser") == 0) {
        return owt_base::FRAME_FORMAT_NELLYMOSER;
    } else {
        return owt_base::FRAME_FORMAT_UNKNOWN;
    }
}

class FrameDestination;
class FrameSource {
public:
    FrameSource() = default;
    virtual ~FrameSource();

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
    std::list<FrameDestination*> m_audio_dests;
    std::shared_mutex m_audio_dests_mutex;
    std::list<FrameDestination*> m_video_dests;
    std::shared_mutex m_video_dests_mutex;
    std::list<FrameDestination*> m_data_dests;
    std::shared_mutex m_data_dests_mutex;
};

class FrameDestination {
public:
    FrameDestination() : m_audio_src(nullptr), m_video_src(nullptr), m_data_src(nullptr) {}
    virtual ~FrameDestination() = default;

    virtual void onFrame(const Frame&) = 0;
    virtual void onMetaData(const MetaData&) {}
    virtual void onVideoSourceChanged() {}

    void setAudioSource(FrameSource*);
    void unsetAudioSource();

    void setVideoSource(FrameSource*);
    void unsetVideoSource();

    void setDataSource(FrameSource*);
    void unsetDataSource();

    bool hasAudioSource() const { return m_audio_src != nullptr; }
    bool hasVideoSource() const { return m_video_src != nullptr; }
    bool hasDataSource() const { return m_data_src != nullptr; }

protected:
    void deliverFeedbackMsg(const FeedbackMsg& msg);

private:
    FrameSource* m_audio_src;
    mutable std::shared_mutex m_audio_src_mutex;
    FrameSource* m_video_src;
    mutable std::shared_mutex m_video_src_mutex;
    FrameSource* m_data_src;
    mutable std::shared_mutex m_data_src_mutex;
};

class VideoFrameDecoder : public FrameSource, public FrameDestination {
public:
    ~VideoFrameDecoder() override = default;
    virtual bool init(FrameFormat) = 0;
};

class VideoFrameProcesser : public FrameSource, public FrameDestination {
public:
    ~VideoFrameProcesser() override = default;
    virtual bool init(FrameFormat format, const uint32_t width, const uint32_t height, const uint32_t frameRate) = 0;
    virtual void drawText(const std::string& textSpec) = 0;
    virtual void clearText() = 0;
};

class VideoFrameAnalyzer : public FrameSource, public FrameDestination {
public:
    ~VideoFrameAnalyzer() override = default;
    virtual bool init(FrameFormat format, const uint32_t width, const uint32_t height, const uint32_t frameRate, const std::string& pluginName) = 0;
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

} // namespace owt_base

#endif /* MediaFramePipeline_h */

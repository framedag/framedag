// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "MediaFramePipeline.h"

#include <mutex>
#include <vector>

namespace owt_base {

FrameSource::~FrameSource()
{
    std::vector<FrameDestination*> audioDests;
    {
        std::unique_lock<std::shared_mutex> lock(m_audio_dests_mutex);
        audioDests.assign(m_audio_dests.begin(), m_audio_dests.end());
        m_audio_dests.clear();
    }
    for (FrameDestination* dest : audioDests) {
        dest->unsetAudioSource();
    }

    std::vector<FrameDestination*> videoDests;
    {
        std::unique_lock<std::shared_mutex> lock(m_video_dests_mutex);
        videoDests.assign(m_video_dests.begin(), m_video_dests.end());
        m_video_dests.clear();
    }
    for (FrameDestination* dest : videoDests) {
        dest->unsetVideoSource();
    }

    std::vector<FrameDestination*> dataDests;
    {
        std::unique_lock<std::shared_mutex> lock(m_data_dests_mutex);
        dataDests.assign(m_data_dests.begin(), m_data_dests.end());
        m_data_dests.clear();
    }
    for (FrameDestination* dest : dataDests) {
        dest->unsetDataSource();
    }
}

void FrameSource::addAudioDestination(FrameDestination* dest)
{
    {
        std::unique_lock<std::shared_mutex> lock(m_audio_dests_mutex);
        m_audio_dests.push_back(dest);
    }
    dest->setAudioSource(this);
}

void FrameSource::addVideoDestination(FrameDestination* dest)
{
    {
        std::unique_lock<std::shared_mutex> lock(m_video_dests_mutex);
        m_video_dests.push_back(dest);
    }
    dest->setVideoSource(this);
}

void FrameSource::addDataDestination(FrameDestination* dest)
{
    {
        std::unique_lock<std::shared_mutex> lock(m_data_dests_mutex);
        m_data_dests.push_back(dest);
    }
    dest->setDataSource(this);
}

void FrameSource::removeAudioDestination(FrameDestination* dest)
{
    {
        std::unique_lock<std::shared_mutex> lock(m_audio_dests_mutex);
        m_audio_dests.remove(dest);
    }
    dest->unsetAudioSource();
}

void FrameSource::removeVideoDestination(FrameDestination* dest)
{
    {
        std::unique_lock<std::shared_mutex> lock(m_video_dests_mutex);
        m_video_dests.remove(dest);
    }
    dest->unsetVideoSource();
}

void FrameSource::removeDataDestination(FrameDestination* dest)
{
    {
        std::unique_lock<std::shared_mutex> lock(m_data_dests_mutex);
        m_data_dests.remove(dest);
    }
    dest->unsetDataSource();
}

void FrameSource::deliverFrame(const Frame& frame)
{
    if (isAudioFrame(frame)) {
        std::shared_lock<std::shared_mutex> lock(m_audio_dests_mutex);
        for (FrameDestination* dest : m_audio_dests) {
            dest->onFrame(frame);
        }
    } else if (isVideoFrame(frame)) {
        std::shared_lock<std::shared_mutex> lock(m_video_dests_mutex);
        for (FrameDestination* dest : m_video_dests) {
            dest->onFrame(frame);
        }
    } else if (isDataFrame(frame)) {
        std::shared_lock<std::shared_mutex> lock(m_data_dests_mutex);
        for (FrameDestination* dest : m_data_dests) {
            dest->onFrame(frame);
        }
    }
}

void FrameSource::deliverMetaData(const MetaData& metadata)
{
    {
        std::shared_lock<std::shared_mutex> lock(m_audio_dests_mutex);
        for (FrameDestination* dest : m_audio_dests) {
            dest->onMetaData(metadata);
        }
    }
    {
        std::shared_lock<std::shared_mutex> lock(m_video_dests_mutex);
        for (FrameDestination* dest : m_video_dests) {
            dest->onMetaData(metadata);
        }
    }
}

void FrameDestination::setAudioSource(FrameSource* src)
{
    std::unique_lock<std::shared_mutex> lock(m_audio_src_mutex);
    m_audio_src = src;
}

void FrameDestination::setVideoSource(FrameSource* src)
{
    {
        std::unique_lock<std::shared_mutex> lock(m_video_src_mutex);
        m_video_src = src;
    }
    onVideoSourceChanged();
}

void FrameDestination::setDataSource(FrameSource* src)
{
    std::unique_lock<std::shared_mutex> lock(m_data_src_mutex);
    m_data_src = src;
}

void FrameDestination::unsetAudioSource()
{
    std::unique_lock<std::shared_mutex> lock(m_audio_src_mutex);
    m_audio_src = nullptr;
}

void FrameDestination::unsetVideoSource()
{
    std::unique_lock<std::shared_mutex> lock(m_video_src_mutex);
    m_video_src = nullptr;
}

void FrameDestination::unsetDataSource()
{
    std::unique_lock<std::shared_mutex> lock(m_data_src_mutex);
    m_data_src = nullptr;
}

void FrameDestination::deliverFeedbackMsg(const FeedbackMsg& msg)
{
    if (msg.type == AUDIO_FEEDBACK) {
        std::shared_lock<std::shared_mutex> lock(m_audio_src_mutex);
        if (m_audio_src) {
            m_audio_src->onFeedback(msg);
        }
    } else if (msg.type == VIDEO_FEEDBACK) {
        std::shared_lock<std::shared_mutex> lock(m_video_src_mutex);
        if (m_video_src) {
            m_video_src->onFeedback(msg);
        }
    } else if (msg.type == DATA_FEEDBACK) {
        std::shared_lock<std::shared_mutex> lock(m_data_src_mutex);
        if (m_data_src) {
            m_data_src->onFeedback(msg);
        }
    }
}

} // namespace owt_base

// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "MediaFramePipeline.h"

#include <algorithm>
#include <vector>

namespace owt_base {

namespace {

void addUnique(std::vector<FrameDestination*>& dests, FrameDestination* dest)
{
    if (!dest) {
        return;
    }
    if (std::find(dests.begin(), dests.end(), dest) == dests.end()) {
        dests.push_back(dest);
    }
}

void removeEntry(std::vector<FrameDestination*>& dests, FrameDestination* dest)
{
    std::erase(dests, dest);
}

void clearSourcePtr(std::atomic<FrameSource*>& slot, FrameSource* expected) noexcept
{
    if (!expected) {
        slot.store(nullptr, std::memory_order_release);
        return;
    }
    slot.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

} // namespace

FrameSource::~FrameSource()
{
    std::vector<FrameDestination*> audioDests;
    {
        std::lock_guard<std::recursive_mutex> lock(m_audio_dests_mutex);
        audioDests.swap(m_audio_dests);
    }
    for (FrameDestination* dest : audioDests) {
        dest->unsetAudioSource(this);
    }

    std::vector<FrameDestination*> videoDests;
    {
        std::lock_guard<std::recursive_mutex> lock(m_video_dests_mutex);
        videoDests.swap(m_video_dests);
    }
    for (FrameDestination* dest : videoDests) {
        dest->unsetVideoSource(this);
    }

    std::vector<FrameDestination*> dataDests;
    {
        std::lock_guard<std::recursive_mutex> lock(m_data_dests_mutex);
        dataDests.swap(m_data_dests);
    }
    for (FrameDestination* dest : dataDests) {
        dest->unsetDataSource(this);
    }
}

void FrameSource::addAudioDestination(FrameDestination* dest)
{
    if (!dest) {
        return;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(m_audio_dests_mutex);
        addUnique(m_audio_dests, dest);
    }
    dest->setAudioSource(this);
}

void FrameSource::addVideoDestination(FrameDestination* dest)
{
    if (!dest) {
        return;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(m_video_dests_mutex);
        addUnique(m_video_dests, dest);
    }
    dest->setVideoSource(this);
}

void FrameSource::addDataDestination(FrameDestination* dest)
{
    if (!dest) {
        return;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(m_data_dests_mutex);
        addUnique(m_data_dests, dest);
    }
    dest->setDataSource(this);
}

void FrameSource::removeAudioDestination(FrameDestination* dest)
{
    if (!dest) {
        return;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(m_audio_dests_mutex);
        removeEntry(m_audio_dests, dest);
    }
    dest->unsetAudioSource(this);
}

void FrameSource::removeVideoDestination(FrameDestination* dest)
{
    if (!dest) {
        return;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(m_video_dests_mutex);
        removeEntry(m_video_dests, dest);
    }
    dest->unsetVideoSource(this);
}

void FrameSource::removeDataDestination(FrameDestination* dest)
{
    if (!dest) {
        return;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(m_data_dests_mutex);
        removeEntry(m_data_dests, dest);
    }
    dest->unsetDataSource(this);
}

void FrameSource::deliverFrame(const Frame& frame)
{
    if (isAudioFrame(frame)) {
        std::lock_guard<std::recursive_mutex> lock(m_audio_dests_mutex);
        const std::vector<FrameDestination*> snapshot = m_audio_dests;
        for (FrameDestination* dest : snapshot) {
            dest->onFrame(frame);
        }
    } else if (isVideoFrame(frame)) {
        std::lock_guard<std::recursive_mutex> lock(m_video_dests_mutex);
        const std::vector<FrameDestination*> snapshot = m_video_dests;
        for (FrameDestination* dest : snapshot) {
            dest->onFrame(frame);
        }
    } else if (isDataFrame(frame)) {
        std::lock_guard<std::recursive_mutex> lock(m_data_dests_mutex);
        const std::vector<FrameDestination*> snapshot = m_data_dests;
        for (FrameDestination* dest : snapshot) {
            dest->onFrame(frame);
        }
    }
}

void FrameSource::deliverMetaData(const MetaData& metadata)
{
    {
        std::lock_guard<std::recursive_mutex> lock(m_audio_dests_mutex);
        const std::vector<FrameDestination*> snapshot = m_audio_dests;
        for (FrameDestination* dest : snapshot) {
            dest->onMetaData(metadata);
        }
    }
    {
        std::lock_guard<std::recursive_mutex> lock(m_video_dests_mutex);
        const std::vector<FrameDestination*> snapshot = m_video_dests;
        for (FrameDestination* dest : snapshot) {
            dest->onMetaData(metadata);
        }
    }
}

FrameDestination::~FrameDestination()
{
    if (FrameSource* src = m_audio_src.exchange(nullptr, std::memory_order_acq_rel)) {
        src->removeAudioDestination(this);
    }
    if (FrameSource* src = m_video_src.exchange(nullptr, std::memory_order_acq_rel)) {
        src->removeVideoDestination(this);
    }
    if (FrameSource* src = m_data_src.exchange(nullptr, std::memory_order_acq_rel)) {
        src->removeDataDestination(this);
    }
}

void FrameDestination::setAudioSource(FrameSource* src)
{
    FrameSource* prev = m_audio_src.exchange(src, std::memory_order_acq_rel);
    if (prev && prev != src) {
        prev->removeAudioDestination(this);
    }
}

void FrameDestination::setVideoSource(FrameSource* src)
{
    FrameSource* prev = m_video_src.exchange(src, std::memory_order_acq_rel);
    if (prev && prev != src) {
        prev->removeVideoDestination(this);
    }
    onVideoSourceChanged();
}

void FrameDestination::setDataSource(FrameSource* src)
{
    FrameSource* prev = m_data_src.exchange(src, std::memory_order_acq_rel);
    if (prev && prev != src) {
        prev->removeDataDestination(this);
    }
}

void FrameDestination::unsetAudioSource(FrameSource* expected)
{
    clearSourcePtr(m_audio_src, expected);
}

void FrameDestination::unsetVideoSource(FrameSource* expected)
{
    clearSourcePtr(m_video_src, expected);
}

void FrameDestination::unsetDataSource(FrameSource* expected)
{
    clearSourcePtr(m_data_src, expected);
}

void FrameDestination::deliverFeedbackMsg(const FeedbackMsg& msg)
{
    FrameSource* src = nullptr;
    switch (msg.type) {
        case AUDIO_FEEDBACK:
            src = m_audio_src.load(std::memory_order_acquire);
            break;
        case VIDEO_FEEDBACK:
            src = m_video_src.load(std::memory_order_acquire);
            break;
        case DATA_FEEDBACK:
            src = m_data_src.load(std::memory_order_acquire);
            break;
    }
    if (src) {
        src->onFeedback(msg);
    }
}

} // namespace owt_base

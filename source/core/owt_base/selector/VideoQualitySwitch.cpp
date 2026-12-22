// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "VideoQualitySwitch.h"

#include <chrono>
#include <cstdlib>

namespace owt_base {

namespace {

// Treat streams frames in a certain period (ms).
constexpr uint64_t kBitrateCountPeriodMs = 5000;
constexpr size_t kBucketNum = 50;
// Minimal period for switching (ms).
constexpr uint64_t kMinimalUpdatePeriodMs = 5000;
constexpr uint64_t kActiveTimeoutMs = 2000;
// Only change source when difference exceeds threshold.
constexpr double kBitrateChangeThreshold = 0.1;

[[nodiscard]] uint64_t steadyNowMs() noexcept
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

} // namespace

DEFINE_LOGGER(VideoQualitySwitch, "owt.VideoQualitySwitch");

VideoQualitySwitch::VideoQualitySwitch(std::vector<FrameSource*> sources)
    : m_sources(std::move(sources))
    , m_bitrateCounters(m_sources.size())
{
    ELOG_DEBUG("Init with sources size: %zu", m_sources.size());
    for (size_t i = 0; i < m_sources.size(); ++i) {
        if (m_sources[i]) {
            m_bitrateCounters[i] = std::make_shared<BitrateCounter>();
            m_sources[i]->addVideoDestination(m_bitrateCounters[i].get());
        } else {
            ELOG_WARN("Empty source for quality switch %zu", i);
        }
    }
    setTargetBitrate(0);
}

VideoQualitySwitch::~VideoQualitySwitch()
{
    int activeIdx = -1;
    {
        std::lock_guard<std::mutex> lock(m_switchMutex);
        activeIdx = m_current;
        m_current = -1;
    }
    if (activeIdx >= 0 && static_cast<size_t>(activeIdx) < m_sources.size() &&
        m_sources[static_cast<size_t>(activeIdx)]) {
        m_sources[static_cast<size_t>(activeIdx)]->removeVideoDestination(this);
    }
    for (size_t i = 0; i < m_sources.size(); ++i) {
        if (m_sources[i] && m_bitrateCounters[i]) {
            m_sources[i]->removeVideoDestination(m_bitrateCounters[i].get());
        }
    }
}

void VideoQualitySwitch::onFrame(const Frame& frame)
{
    if (frame.additionalInfo.video.isKeyFrame) {
        m_keyFrameArrived.store(true, std::memory_order_release);
    }
    if (m_keyFrameArrived.load(std::memory_order_acquire)) {
        deliverFrame(frame);
    }
}

void VideoQualitySwitch::onMetaData(const MetaData& metadata)
{
    deliverMetaData(metadata);
}

void VideoQualitySwitch::onFeedback(const FeedbackMsg& msg)
{
    if (msg.type == VIDEO_FEEDBACK && msg.cmd == SET_BITRATE) {
        setTargetBitrate(static_cast<uint32_t>(msg.data.kbps) * 1000u);
    } else {
        deliverFeedbackMsg(msg);
    }
}

void VideoQualitySwitch::setTargetBitrate(uint32_t targetBps)
{
    ELOG_DEBUG("setTargetBitrate %u %p", targetBps, static_cast<const void*>(this));

    FrameSource* oldSource = nullptr;
    FrameSource* newSource = nullptr;
    bool requestKeyFrame = false;

    {
        std::lock_guard<std::mutex> lock(m_switchMutex);
        const uint64_t tsNow = steadyNowMs();
        if (m_lastUpdateTime > 0 && tsNow >= m_lastUpdateTime &&
            (tsNow - m_lastUpdateTime) < kMinimalUpdatePeriodMs) {
            return;
        }
        m_lastUpdateTime = tsNow;

        int selected = -1;
        uint32_t selectedBitrate = 0;
        for (size_t i = 0; i < m_sources.size(); ++i) {
            if (!m_sources[i] || !m_bitrateCounters[i]) {
                continue;
            }
            const uint32_t bitrate = m_bitrateCounters[i]->bitrate();
            ELOG_DEBUG("BitrateCounter bitrate %zu: %u %p", i, bitrate, static_cast<const void*>(this));
            const int64_t diffNew = std::llabs(static_cast<int64_t>(bitrate) - static_cast<int64_t>(targetBps));
            const int64_t diffCur = std::llabs(static_cast<int64_t>(selectedBitrate) - static_cast<int64_t>(targetBps));
            if (selected < 0 || diffNew < diffCur) {
                selected = static_cast<int>(i);
                selectedBitrate = bitrate;
            }
        }

        if (selected == m_current) {
            return;
        }

        if (selected >= 0 && m_current >= 0 &&
            m_bitrateCounters[static_cast<size_t>(selected)] &&
            m_bitrateCounters[static_cast<size_t>(m_current)]) {
            const double newBitrate = static_cast<double>(m_bitrateCounters[static_cast<size_t>(selected)]->bitrate());
            const double oldBitrate = static_cast<double>(m_bitrateCounters[static_cast<size_t>(m_current)]->bitrate()) + 1.0;
            const double diff = std::abs(newBitrate - oldBitrate) / oldBitrate;
            if (diff < kBitrateChangeThreshold) {
                ELOG_DEBUG("No change when less than threshold: %f", diff);
                return;
            }
        }

        if (m_current >= 0 && static_cast<size_t>(m_current) < m_sources.size()) {
            oldSource = m_sources[static_cast<size_t>(m_current)];
        }
        m_current = selected;
        if (m_current >= 0 && static_cast<size_t>(m_current) < m_sources.size()) {
            newSource = m_sources[static_cast<size_t>(m_current)];
            m_keyFrameArrived.store(false, std::memory_order_release);
            requestKeyFrame = true;
        }
    }

    if (oldSource) {
        oldSource->removeVideoDestination(this);
    }
    if (newSource) {
        newSource->addVideoDestination(this);
        if (requestKeyFrame) {
            FeedbackMsg feedback(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
            deliverFeedbackMsg(feedback);
        }
    }
}

void VideoQualitySwitch::BitrateCounter::onFrame(const Frame& frame)
{
    ELOG_TRACE("BitrateCounter onFrame %u %p", frame.length, static_cast<const void*>(this));
    const uint64_t tsNow = steadyNowMs();
    constexpr uint64_t kBucketIntervalMs = kBitrateCountPeriodMs / kBucketNum;
    const uint64_t bits = static_cast<uint64_t>(frame.length) * 8ULL;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_timeFrames.empty() || (tsNow >= m_timeFrames.back().timeStamp &&
                                 (tsNow - m_timeFrames.back().timeStamp) >= kBucketIntervalMs)) {
        m_timeFrames.push_back(Bucket{.timeStamp = tsNow, .totalBits = 0});
    }
    m_timeFrames.back().totalBits += bits;
    m_totalBits += bits;

    while (m_timeFrames.size() > kBucketNum) {
        m_totalBits -= m_timeFrames.front().totalBits;
        m_timeFrames.pop_front();
    }
}

uint32_t VideoQualitySwitch::BitrateCounter::bitrate() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_timeFrames.empty()) {
        return 0;
    }
    const uint64_t tsNow = steadyNowMs();
    const uint64_t tsLast = m_timeFrames.back().timeStamp;
    if (tsNow >= tsLast && (tsNow - tsLast) > kActiveTimeoutMs) {
        ELOG_DEBUG("Not active %p", static_cast<const void*>(this));
        return 0;
    }
    const uint64_t countedMs = static_cast<uint64_t>(m_timeFrames.size()) *
                               (kBitrateCountPeriodMs / kBucketNum);
    if (countedMs == 0) {
        return 0;
    }
    return static_cast<uint32_t>((m_totalBits * 1000ULL) / countedMs);
}

} // namespace owt_base

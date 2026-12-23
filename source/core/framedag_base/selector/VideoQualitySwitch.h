// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_BASE_SELECTOR_VIDEO_QUALITY_SWITCH_H
#define FRAMEDAG_BASE_SELECTOR_VIDEO_QUALITY_SWITCH_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

#include <logger.h>

#include "MediaFramePipeline.h"

namespace framedag_base {

class VideoQualitySwitch final : public FrameSource,
                                 public FrameDestination {
    DECLARE_LOGGER();

public:
    explicit VideoQualitySwitch(std::vector<FrameSource*> sources);
    ~VideoQualitySwitch() override;

    VideoQualitySwitch(const VideoQualitySwitch&) = delete;
    VideoQualitySwitch& operator=(const VideoQualitySwitch&) = delete;
    VideoQualitySwitch(VideoQualitySwitch&&) = delete;
    VideoQualitySwitch& operator=(VideoQualitySwitch&&) = delete;

    // Implements FrameDestination
    void onFrame(const Frame&) override;
    void onMetaData(const MetaData&) override;

    // Implements FrameSource
    void onFeedback(const FeedbackMsg& msg) override;

    void setTargetBitrate(uint32_t targetBps);

    class BitrateCounter final : public FrameDestination {
    public:
        BitrateCounter() = default;
        ~BitrateCounter() override = default;

        BitrateCounter(const BitrateCounter&) = delete;
        BitrateCounter& operator=(const BitrateCounter&) = delete;

        void onFrame(const Frame&) override;
        [[nodiscard]] uint32_t bitrate() const;

    private:
        struct Bucket {
            uint64_t timeStamp = 0;
            uint64_t totalBits = 0;
        };
        mutable std::mutex m_mutex;
        std::deque<Bucket> m_timeFrames;
        uint64_t m_totalBits = 0;
    };

private:
    std::vector<FrameSource*> m_sources;
    std::vector<std::shared_ptr<BitrateCounter>> m_bitrateCounters;
    std::mutex m_switchMutex;
    int m_current = -1;
    std::atomic<bool> m_keyFrameArrived{false};
    uint64_t m_lastUpdateTime = 0;
};

} // namespace framedag_base

#endif // FRAMEDAG_BASE_SELECTOR_VIDEO_QUALITY_SWITCH_H

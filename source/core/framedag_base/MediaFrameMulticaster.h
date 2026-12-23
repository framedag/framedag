// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef MediaFrameMulticaster_h
#define MediaFrameMulticaster_h

#include <atomic>
#include <cstdint>
#include <memory>

#include <JobTimer.h>

#include "MediaFramePipeline.h"

namespace framedag_base {

class MediaFrameMulticaster : public FrameSource,
                              public FrameDestination,
                              public JobTimerListener {
public:
    MediaFrameMulticaster();
    ~MediaFrameMulticaster() override;

    MediaFrameMulticaster(const MediaFrameMulticaster&) = delete;
    MediaFrameMulticaster& operator=(const MediaFrameMulticaster&) = delete;
    MediaFrameMulticaster(MediaFrameMulticaster&&) = delete;
    MediaFrameMulticaster& operator=(MediaFrameMulticaster&&) = delete;

    // Implements FrameSource.
    void onFeedback(const FeedbackMsg&) override;

    // Implements FrameDestination.
    void onFrame(const Frame&) override;
    void onMetaData(const MetaData&) override;

    // Implements JobTimerListener.
    void onTimeout() override;

private:
    std::shared_ptr<SharedJobTimer> m_feedbackTimer;
    std::atomic<uint32_t> m_pendingKeyFrameRequests{0};
};

} // namespace framedag_base

#endif /* MediaFrameMulticaster_h */

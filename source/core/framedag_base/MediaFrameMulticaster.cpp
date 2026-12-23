// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "MediaFrameMulticaster.h"

namespace framedag_base {

MediaFrameMulticaster::MediaFrameMulticaster()
    : m_feedbackTimer(SharedJobTimer::GetSharedFrequencyTimer(1))
{
    m_feedbackTimer->addListener(this);
}

MediaFrameMulticaster::~MediaFrameMulticaster()
{
    if (m_feedbackTimer) {
        m_feedbackTimer->removeListener(this);
    }
}

void MediaFrameMulticaster::onFeedback(const FeedbackMsg& msg)
{
    if (msg.type == VIDEO_FEEDBACK && msg.cmd == REQUEST_KEY_FRAME) {
        if (m_pendingKeyFrameRequests.fetch_add(1u, std::memory_order_acq_rel) == 0u) {
            FeedbackMsg keyReq(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
            deliverFeedbackMsg(keyReq);
        }
    } else if (msg.type == AUDIO_FEEDBACK) {
        deliverFeedbackMsg(msg);
    }
}

void MediaFrameMulticaster::onFrame(const Frame& frame)
{
    deliverFrame(frame);
}

void MediaFrameMulticaster::onMetaData(const MetaData& metadata)
{
    deliverMetaData(metadata);
}

void MediaFrameMulticaster::onTimeout()
{
    if (m_pendingKeyFrameRequests.exchange(0u, std::memory_order_acq_rel) > 1u) {
        FeedbackMsg keyReq(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
        deliverFeedbackMsg(keyReq);
    }
}

} // namespace framedag_base

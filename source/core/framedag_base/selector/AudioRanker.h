// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_BASE_SELECTOR_AUDIO_RANKER_H
#define FRAMEDAG_BASE_SELECTOR_AUDIO_RANKER_H

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <logger.h>

#include "IOService.h"
#include "MediaFramePipeline.h"

namespace framedag_base {

class AudioRanker final {
    DECLARE_LOGGER();

public:
    class Visitor {
    public:
        virtual ~Visitor() = default;
        // Updates contain a vector of (streamId, role) pairs.
        virtual void onRankChange(
            std::vector<std::pair<std::string, std::string>> updates) = 0;
    };

    class AudioLevelProcessor final : public FrameDestination,
                                      public FrameSource {
    public:
        AudioLevelProcessor(AudioRanker* parent,
                            FrameSource* source,
                            std::string streamId,
                            std::string ownerId);
        ~AudioLevelProcessor() override;

        AudioLevelProcessor(const AudioLevelProcessor&) = delete;
        AudioLevelProcessor& operator=(const AudioLevelProcessor&) = delete;

        // Implements FrameDestination
        void onFrame(const Frame&) override;
        // Implements FrameSource
        void onFeedback(const FeedbackMsg&) override;

        [[nodiscard]] const std::string& streamId() const noexcept { return m_streamId; }
        [[nodiscard]] const std::string& ownerId() const noexcept { return m_ownerId; }
        [[nodiscard]] uint64_t lastUpdateTime() const noexcept
        {
            return m_lastUpdateTime.load(std::memory_order_acquire);
        }

        void setLinkedOutput(FrameDestination* output);
        [[nodiscard]] FrameDestination* linkedOutput();

        void deliverOwnerData();

        void setIter(std::multimap<int, std::shared_ptr<AudioLevelProcessor>>::iterator it)
        {
            m_iter = it;
        }
        [[nodiscard]] std::multimap<int, std::shared_ptr<AudioLevelProcessor>>::iterator iter() const
        {
            return m_iter;
        }

    private:
        AudioRanker* m_parent;
        FrameSource* m_source;
        std::string m_streamId;
        std::string m_ownerId;
        std::atomic<uint64_t> m_lastUpdateTime{0};
        std::multimap<int, std::shared_ptr<AudioLevelProcessor>>::iterator m_iter;
        std::mutex m_mutex;
        FrameDestination* m_linkedOutput = nullptr;
    };

    AudioRanker(Visitor* visitor, bool detectMute = true, uint32_t minChangeInterval = 200);
    ~AudioRanker();

    AudioRanker(const AudioRanker&) = delete;
    AudioRanker& operator=(const AudioRanker&) = delete;
    AudioRanker(AudioRanker&&) = delete;
    AudioRanker& operator=(AudioRanker&&) = delete;

    // Append output to the top K.
    void addOutput(FrameDestination* output);
    // Add input with associated stream and owner ID.
    void addInput(FrameSource* input, std::string streamId, std::string ownerId);
    // Remove input with stream ID.
    void removeInput(std::string streamId);
    // Update input audio level with stream ID.
    void updateInput(std::string streamId, int level);

private:
    void addOutputInternal(FrameDestination* output);
    void updateInputInternal(const std::string& streamId, int level, bool triggerChange = true);
    void triggerRankChange();

    bool m_detectMute;
    bool m_stashChange = false;
    uint32_t m_minChangeInterval;
    uint64_t m_lastChangeTime = 0;
    std::vector<FrameDestination*> m_unlinkedOutputs;
    std::unordered_map<FrameDestination*, int> m_outputIndexes;
    std::unordered_map<std::string, std::shared_ptr<AudioLevelProcessor>> m_processors;
    std::multimap<int, std::shared_ptr<AudioLevelProcessor>> m_topK;
    std::multimap<int, std::shared_ptr<AudioLevelProcessor>> m_others;

    std::shared_ptr<std::atomic<bool>> m_alive;
    std::shared_ptr<IOService> m_service;

    std::vector<std::pair<std::string, std::string>> m_lastUpdates;
    Visitor* m_visitor;
};

} // namespace framedag_base

#endif // FRAMEDAG_BASE_SELECTOR_AUDIO_RANKER_H

// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "AudioRanker.h"

#include <chrono>

namespace owt_base {

namespace {

// Treat streams without frames in a certain period as muted.
constexpr uint64_t kNoFrameThresholdMs = 600;

[[nodiscard]] uint64_t steadyNowMs() noexcept
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

} // namespace

DEFINE_LOGGER(AudioRanker, "owt.AudioRanker");

AudioRanker::AudioRanker(Visitor* visitor, bool detectMute, uint32_t minChangeInterval)
    : m_detectMute(detectMute)
    , m_minChangeInterval(minChangeInterval)
    , m_alive(std::make_shared<std::atomic<bool>>(true))
    , m_service(std::make_shared<IOService>())
    , m_visitor(visitor)
{
}

AudioRanker::~AudioRanker()
{
    m_alive->store(false, std::memory_order_release);
    // Synchronously drain queued state before member destruction to prevent UAF.
    m_service->sync([this]() {
        m_processors.clear();
        m_topK.clear();
        m_others.clear();
        m_unlinkedOutputs.clear();
        m_outputIndexes.clear();
        m_visitor = nullptr;
    });
}

void AudioRanker::addOutput(FrameDestination* output)
{
    if (!output) {
        return;
    }
    ELOG_DEBUG("addOutput");
    auto alive = m_alive;
    m_service->post([this, alive, output]() {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        addOutputInternal(output);
    });
}

void AudioRanker::addOutputInternal(FrameDestination* output)
{
    ELOG_DEBUG("addOutput %p %zu", static_cast<void*>(output), m_outputIndexes.size());
    if (m_outputIndexes.count(output) == 0) {
        m_outputIndexes.emplace(output, static_cast<int>(m_outputIndexes.size()));
    }
    if (m_others.empty()) {
        m_unlinkedOutputs.push_back(output);
    } else {
        auto it = std::prev(m_others.end());
        auto newIt = m_topK.emplace(it->first, it->second);
        m_others.erase(it);
        newIt->second->setLinkedOutput(output);
        newIt->second->setIter(newIt);
    }
    ELOG_DEBUG("triggerRankChange when addOutput");
    triggerRankChange();
}

void AudioRanker::addInput(FrameSource* input, std::string streamId, std::string ownerId)
{
    if (!input) {
        return;
    }
    ELOG_DEBUG("addInput: %s %s", streamId.c_str(), ownerId.c_str());
    auto alive = m_alive;
    m_service->post([this, alive, input, streamId = std::move(streamId), ownerId = std::move(ownerId)]() mutable {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (m_processors.count(streamId) > 0) {
            return;
        }
        auto audioProc = std::make_shared<AudioLevelProcessor>(this, input, streamId, std::move(ownerId));
        m_processors.emplace(streamId, audioProc);
        if (m_unlinkedOutputs.empty()) {
            auto newIt = m_others.emplace(0, audioProc);
            audioProc->setIter(newIt);
        } else {
            FrameDestination* output = m_unlinkedOutputs.back();
            m_unlinkedOutputs.pop_back();
            audioProc->setLinkedOutput(output);
            auto newIt = m_topK.emplace(0, audioProc);
            audioProc->setIter(newIt);
            ELOG_DEBUG("triggerRankChange when addInput");
            triggerRankChange();
        }
    });
}

void AudioRanker::removeInput(std::string streamId)
{
    ELOG_DEBUG("removeInput: %s", streamId.c_str());
    auto alive = m_alive;
    m_service->sync([this, alive, streamId = std::move(streamId)]() {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        auto procIt = m_processors.find(streamId);
        if (procIt == m_processors.end()) {
            return;
        }
        auto audioProc = std::move(procIt->second);
        m_processors.erase(procIt);

        if (FrameDestination* linked = audioProc->linkedOutput()) {
            m_topK.erase(audioProc->iter());
            addOutputInternal(linked);
        } else {
            m_others.erase(audioProc->iter());
        }
    });
}

void AudioRanker::updateInput(std::string streamId, int level)
{
    ELOG_TRACE("updateInput %s", streamId.c_str());
    auto alive = m_alive;
    m_service->post([this, alive, streamId = std::move(streamId), level]() {
        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        updateInputInternal(streamId, level, true);
    });
}

void AudioRanker::updateInputInternal(const std::string& streamId, int level, bool triggerChange)
{
    ELOG_TRACE("updateInputInternal %s %d", streamId.c_str(), level);
    auto procIt = m_processors.find(streamId);
    if (procIt == m_processors.end()) {
        return;
    }

    auto audioProc = procIt->second;
    if (audioProc->linkedOutput()) {
        bool inTopK = true;
        if (!m_others.empty()) {
            auto it = std::prev(m_others.end());
            if (it->first > level) {
                inTopK = false;
                auto newIt = m_topK.emplace(it->first, it->second);
                m_others.erase(it);
                newIt->second->setLinkedOutput(audioProc->linkedOutput());
                newIt->second->setIter(newIt);

                newIt = m_others.emplace(level, audioProc);
                m_topK.erase(audioProc->iter());
                audioProc->setLinkedOutput(nullptr);
                audioProc->setIter(newIt);
                ELOG_TRACE("triggerRankChange updateInputInternal %s remove in top", streamId.c_str());
                if (triggerChange) {
                    triggerRankChange();
                }
            }
        }

        if (inTopK && level != audioProc->iter()->first) {
            ELOG_DEBUG("Top K internal change: %s %s",
                       audioProc->streamId().c_str(), audioProc->ownerId().c_str());
            size_t sameLevelNum = 0;
            const int oldLevel = audioProc->iter()->first;
            auto oldUp = m_topK.upper_bound(oldLevel);
            if (oldUp == m_topK.end()) {
                sameLevelNum = m_topK.count(oldLevel);
            }
            m_topK.erase(audioProc->iter());
            auto newIt = m_topK.emplace(level, audioProc);
            audioProc->setIter(newIt);
            auto newUp = m_topK.upper_bound(level);
            if ((oldUp != newUp || (sameLevelNum > 1 && level > oldLevel)) && triggerChange) {
                ELOG_DEBUG("Top K internal trigger");
                triggerRankChange();
            }
        }
    } else {
        bool inTopK = false;
        if (!m_topK.empty()) {
            auto it = m_topK.begin();
            if (level > it->first) {
                inTopK = true;
                auto newIt = m_topK.emplace(level, audioProc);
                m_others.erase(audioProc->iter());
                audioProc->setLinkedOutput(it->second->linkedOutput());
                audioProc->setIter(newIt);

                newIt = m_others.emplace(it->first, it->second);
                m_topK.erase(it);
                newIt->second->setLinkedOutput(nullptr);
                newIt->second->setIter(newIt);
                ELOG_TRACE("triggerRankChange updateInputInternal %s add in top", streamId.c_str());
                if (triggerChange) {
                    triggerRankChange();
                }
            }
        }

        if (!inTopK && level != audioProc->iter()->first) {
            m_others.erase(audioProc->iter());
            auto newIt = m_others.emplace(level, audioProc);
            audioProc->setIter(newIt);
        }
    }

    if (triggerChange && m_stashChange) {
        ELOG_TRACE("triggerRankChange updateInputInternal stash");
        triggerRankChange();
    }
}

void AudioRanker::triggerRankChange()
{
    const uint64_t tsNow = steadyNowMs();
    ELOG_TRACE("triggerRankChange %llu, %llu",
               static_cast<unsigned long long>(tsNow),
               static_cast<unsigned long long>(m_lastChangeTime));
    if (tsNow >= m_lastChangeTime && (tsNow - m_lastChangeTime) < m_minChangeInterval) {
        ELOG_TRACE("within change interval");
        m_stashChange = true;
        return;
    }
    m_lastChangeTime = tsNow;
    m_stashChange = false;

    if (!m_visitor) {
        return;
    }

    ELOG_DEBUG("update output size: %zu", m_outputIndexes.size());
    std::vector<std::pair<std::string, std::string>> updates(m_outputIndexes.size());

    if (m_detectMute) {
        std::vector<std::string> mutedStreamIds;
        for (const auto& [level, audioProc] : m_topK) {
            (void)level;
            const uint64_t lastTs = audioProc->lastUpdateTime();
            if (tsNow >= lastTs && (tsNow - lastTs) > kNoFrameThresholdMs) {
                mutedStreamIds.push_back(audioProc->streamId());
            }
        }
        for (const std::string& mutedId : mutedStreamIds) {
            ELOG_DEBUG("muted stream: %s", mutedId.c_str());
            updateInputInternal(mutedId, 0, false);
        }
    }

    size_t order = 0;
    for (const auto& [level, audioProc] : m_topK) {
        (void)level;
        ++order;
        FrameDestination* output = audioProc->linkedOutput();
        auto idxIt = m_outputIndexes.find(output);
        if (idxIt == m_outputIndexes.end()) {
            continue;
        }
        const int index = idxIt->second;
        ELOG_DEBUG("update output index: %d, streamId: %s",
                   index, audioProc->streamId().c_str());
        updates[static_cast<size_t>(index)].first = audioProc->streamId();
        updates[static_cast<size_t>(index)].second = (order == m_topK.size() ? "major" : "minor");
    }

    if (updates != m_lastUpdates) {
        ELOG_DEBUG("Notify rank changes");
        m_lastUpdates = updates;
        m_visitor->onRankChange(std::move(updates));
    }
}

//=============================================================================

AudioRanker::AudioLevelProcessor::AudioLevelProcessor(AudioRanker* parent,
                                                      FrameSource* source,
                                                      std::string streamId,
                                                      std::string ownerId)
    : m_parent(parent)
    , m_source(source)
    , m_streamId(std::move(streamId))
    , m_ownerId(std::move(ownerId))
{
    if (m_source) {
        m_source->addAudioDestination(this);
    }
}

AudioRanker::AudioLevelProcessor::~AudioLevelProcessor()
{
    if (m_source) {
        m_source->removeAudioDestination(this);
    }
}

void AudioRanker::AudioLevelProcessor::setLinkedOutput(FrameDestination* output)
{
    FrameDestination* prev = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        prev = m_linkedOutput;
        m_linkedOutput = output;
    }
    if (prev && prev != output) {
        removeAudioDestination(prev);
    }
    if (output && prev != output) {
        addAudioDestination(output);
    }
    deliverOwnerData();
}

FrameDestination* AudioRanker::AudioLevelProcessor::linkedOutput()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_linkedOutput;
}

void AudioRanker::AudioLevelProcessor::onFrame(const Frame& frame)
{
    deliverFrame(frame);

    if (frame.additionalInfo.audio.voice) {
        const uint64_t tsNow = steadyNowMs();
        const int revLevel = 127 - static_cast<int>(frame.additionalInfo.audio.audioLevel);
        m_lastUpdateTime.store(tsNow, std::memory_order_release);
        if (m_parent) {
            m_parent->updateInput(m_streamId, revLevel);
        }
    } else {
        ELOG_TRACE("Frame from %p has no voice", static_cast<const void*>(m_source));
    }
}

void AudioRanker::AudioLevelProcessor::onFeedback(const FeedbackMsg& msg)
{
    if (msg.type == AUDIO_FEEDBACK && msg.cmd == REQUEST_OWNER_ID) {
        deliverOwnerData();
    }
}

void AudioRanker::AudioLevelProcessor::deliverOwnerData()
{
    ELOG_DEBUG("deliver ownerID as metadata %s", m_ownerId.c_str());
    MetaData ownerData{};
    ownerData.type = META_DATA_OWNER_ID;
    ownerData.payload = reinterpret_cast<uint8_t*>(const_cast<char*>(m_ownerId.data()));
    ownerData.length = static_cast<uint32_t>(m_ownerId.size());
    deliverMetaData(ownerData);
}

} // namespace owt_base

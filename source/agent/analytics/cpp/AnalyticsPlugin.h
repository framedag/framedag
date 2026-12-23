// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_ANALYTICS_PLUGIN_H_
#define FRAMEDAG_ANALYTICS_PLUGIN_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include <I420Buffer.h>

namespace framedag_analytics {

struct AnalysisResult {
    std::string kind;
    int64_t timestampMs = 0;
    std::string payloadJson;
};

// Implement this interface to plug in external AI video stacks (ONNX Runtime, TensorRT, etc.).
class IVideoAnalyzer {
public:
    virtual ~IVideoAnalyzer() = default;
    [[nodiscard]] virtual std::string name() const = 0;
    virtual bool configure(const std::string& configJson)
    {
        (void)configJson;
        return true;
    }
    [[nodiscard]] virtual std::optional<AnalysisResult> analyze(const framedag_base::I420Buffer& frame,
                                                  uint32_t rtpTimestamp) = 0;
};

// Implement this interface to plug in external AI audio stacks (Whisper ASR, VAD, moderation, etc.).
class IAudioAnalyzer {
public:
    virtual ~IAudioAnalyzer() = default;
    [[nodiscard]] virtual std::string name() const = 0;
    virtual bool configure(const std::string& configJson)
    {
        (void)configJson;
        return true;
    }
    [[nodiscard]] virtual std::optional<AnalysisResult> analyze(const int16_t* pcm48kStereo,
                                                  size_t samplesPerChannel,
                                                  uint32_t rtpTimestamp) = 0;
};

class AnalyticsPluginRegistry {
public:
    using VideoFactory = std::function<std::unique_ptr<IVideoAnalyzer>()>;
    using AudioFactory = std::function<std::unique_ptr<IAudioAnalyzer>()>;

    static AnalyticsPluginRegistry& instance()
    {
        static AnalyticsPluginRegistry reg;
        return reg;
    }

    void registerVideoAnalyzer(const std::string& name, VideoFactory factory)
    {
        std::scoped_lock lock(m_mutex);
        m_videoFactories[name] = std::move(factory);
    }

    void registerAudioAnalyzer(const std::string& name, AudioFactory factory)
    {
        std::scoped_lock lock(m_mutex);
        m_audioFactories[name] = std::move(factory);
    }

    [[nodiscard]] std::unique_ptr<IVideoAnalyzer> createVideoAnalyzer(const std::string& name) const
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_videoFactories.find(name);
        if (it == m_videoFactories.end()) {
            return nullptr;
        }
        return it->second();
    }

    [[nodiscard]] std::unique_ptr<IAudioAnalyzer> createAudioAnalyzer(const std::string& name) const
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_audioFactories.find(name);
        if (it == m_audioFactories.end()) {
            return nullptr;
        }
        return it->second();
    }

private:
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, VideoFactory> m_videoFactories;
    std::unordered_map<std::string, AudioFactory> m_audioFactories;
};

} // namespace framedag_analytics

#endif // FRAMEDAG_ANALYTICS_PLUGIN_H_

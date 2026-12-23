// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_ANALYTICS_BUILTIN_ANALYZERS_H_
#define OWT_ANALYTICS_BUILTIN_ANALYZERS_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "AnalyticsPlugin.h"

namespace owt_analytics {

class MotionDetectorAnalyzer final : public IVideoAnalyzer {
public:
    [[nodiscard]] std::string name() const override { return "motion"; }
    bool configure(const std::string& configJson) override;
    [[nodiscard]] std::optional<AnalysisResult> analyze(const owt_base::I420Buffer& frame,
                                          uint32_t rtpTimestamp) override;

private:
    double m_threshold = 4.0;
    uint64_t m_frameIndex = 0;
    int m_prevWidth = 0;
    int m_prevHeight = 0;
    std::vector<uint8_t> m_prevY;
};

class AudioEnergyAnalyzer final : public IAudioAnalyzer {
public:
    [[nodiscard]] std::string name() const override { return "audio-energy"; }
    bool configure(const std::string& configJson) override;
    [[nodiscard]] std::optional<AnalysisResult> analyze(const int16_t* pcm48kStereo,
                                          size_t samplesPerChannel,
                                          uint32_t rtpTimestamp) override;

private:
    double m_speechThresholdDbfs = -45.0;
};

void registerBuiltinAnalyzers();

} // namespace owt_analytics

#endif // OWT_ANALYTICS_BUILTIN_ANALYZERS_H_

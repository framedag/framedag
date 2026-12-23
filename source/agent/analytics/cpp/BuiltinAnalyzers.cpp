// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "BuiltinAnalyzers.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <ranges>

#include <nlohmann/json.hpp>

namespace framedag_analytics {

using json = nlohmann::json;

namespace {

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

bool MotionDetectorAnalyzer::configure(const std::string& configJson)
{
    if (configJson.empty()) {
        return true;
    }
    auto j = json::parse(configJson, nullptr, false);
    if (!j.is_discarded() && j.is_object() && j.contains("threshold") && j["threshold"].is_number()) {
        m_threshold = j["threshold"].get<double>();
    }
    return true;
}

std::optional<AnalysisResult> MotionDetectorAnalyzer::analyze(const framedag_base::I420Buffer& frame,
                                                              uint32_t /*rtpTimestamp*/)
{
    const int w = frame.width();
    const int h = frame.height();
    if (w <= 0 || h <= 0) {
        return std::nullopt;
    }

    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<uint8_t> curY(total);
    uint64_t lumaSum = 0;
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = frame.DataY() + y * frame.StrideY();
        uint8_t* dst = curY.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = 0; x < w; ++x) {
            dst[x] = row[x];
            lumaSum += row[x];
        }
    }

    double motionScore = 0.0;
    if (m_prevWidth == w && m_prevHeight == h && m_prevY.size() == total) {
        uint64_t diffSum = 0;
        for (size_t i = 0; i < total; ++i) {
            diffSum += static_cast<uint64_t>(std::abs(static_cast<int>(curY[i]) - static_cast<int>(m_prevY[i])));
        }
        motionScore = static_cast<double>(diffSum) / static_cast<double>(total);
    }

    m_prevY = std::move(curY);
    m_prevWidth = w;
    m_prevHeight = h;

    const double meanLuma = static_cast<double>(lumaSum) / static_cast<double>(total);
    const bool motionDetected = motionScore >= m_threshold;

    AnalysisResult res;
    res.kind = "video_motion";
    res.timestampMs = nowMs();
    res.payloadJson = json{
        {"motionScore", motionScore},
        {"meanLuma", meanLuma},
        {"motionDetected", motionDetected},
        {"width", w},
        {"height", h},
        {"frameIndex", m_frameIndex++},
    }.dump();
    return res;
}

bool AudioEnergyAnalyzer::configure(const std::string& configJson)
{
    if (configJson.empty()) {
        return true;
    }
    auto j = json::parse(configJson, nullptr, false);
    if (!j.is_discarded() && j.is_object() && j.contains("speechThresholdDbfs") &&
        j["speechThresholdDbfs"].is_number()) {
        m_speechThresholdDbfs = j["speechThresholdDbfs"].get<double>();
    }
    return true;
}

std::optional<AnalysisResult> AudioEnergyAnalyzer::analyze(const int16_t* pcm48kStereo,
                                                           size_t samplesPerChannel,
                                                           uint32_t /*rtpTimestamp*/)
{
    if (!pcm48kStereo || samplesPerChannel == 0) {
        return std::nullopt;
    }
    const size_t total = samplesPerChannel * 2;
    double sumSq = 0.0;
    int32_t peak = 0;
    for (size_t i = 0; i < total; ++i) {
        const int32_t s = pcm48kStereo[i];
        const int32_t a = std::abs(s);
        if (a > peak) peak = a;
        const double norm = static_cast<double>(s) / 32768.0;
        sumSq += norm * norm;
    }
    const double rms = std::sqrt(sumSq / static_cast<double>(total));
    const double rmsDbfs = (rms > 1e-9) ? (20.0 * std::log10(rms)) : -100.0;
    const bool speechActive = rmsDbfs >= m_speechThresholdDbfs;

    AnalysisResult res;
    res.kind = "audio_energy";
    res.timestampMs = nowMs();
    res.payloadJson = json{
        {"rmsDbfs", rmsDbfs},
        {"peak", peak},
        {"speechActive", speechActive},
        {"samples", samplesPerChannel},
    }.dump();
    return res;
}

void registerBuiltinAnalyzers()
{
    static std::once_flag once;
    std::call_once(once, [] {
        AnalyticsPluginRegistry::instance().registerVideoAnalyzer(
            "motion", [] { return std::make_unique<MotionDetectorAnalyzer>(); });
        AnalyticsPluginRegistry::instance().registerAudioAnalyzer(
            "audio-energy", [] { return std::make_unique<AudioEnergyAnalyzer>(); });
    });
}

} // namespace framedag_analytics

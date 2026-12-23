// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_AUDIO_MIXER_ENGINE_H_
#define FRAMEDAG_AUDIO_MIXER_ENGINE_H_

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <MediaFrameMulticaster.h>
#include <MediaFramePipeline.h>
#include <logger.h>

#include "AudioCodec.h"

namespace framedag_audio {

using VadCallback = std::function<void(const std::string& activeStreamId,
                                       const std::string& owner,
                                       const std::string& codec)>;

class AudioInputNode final : public framedag_base::FrameDestination {
    DECLARE_LOGGER();

public:
    AudioInputNode(std::string streamId, std::string ownerId, std::string codec);
    ~AudioInputNode() override = default;

    [[nodiscard]] const std::string& streamId() const noexcept { return m_streamId; }
    [[nodiscard]] const std::string& ownerId() const noexcept { return m_ownerId; }
    [[nodiscard]] const std::string& codec() const noexcept { return m_codec; }

    void setActive(bool active);
    [[nodiscard]] bool isActive() const noexcept { return m_active.load(std::memory_order_acquire); }

    // FrameDestination
    void onFrame(const framedag_base::Frame& frame) override;

    // Pops one 20ms interleaved 48kHz stereo PCM frame.
    bool popFrame(std::array<int16_t, kMixInterleavedSamples>& out, double& outRms);

    [[nodiscard]] double lastRms() const noexcept { return m_lastRms.load(std::memory_order_acquire); }

private:
    static constexpr size_t kMaxQueuedFrames = 10; // 200ms bounded jitter buffer

    std::string m_streamId;
    std::string m_ownerId;
    std::string m_codec;
    std::atomic<bool> m_active{true};
    std::atomic<double> m_lastRms{0.0};

    std::mutex m_mutex;
    AudioDecoder m_decoder;
    std::vector<int16_t> m_pendingPcm;
    std::deque<std::array<int16_t, kMixInterleavedSamples>> m_fifo;
};

struct AudioMixOutputInfo {
    std::string streamId;
    std::string forWhom;
    framedag_base::FrameFormat format = framedag_base::FRAME_FORMAT_OPUS;
    std::string codec;
    std::shared_ptr<framedag_base::MediaFrameMulticaster> multicaster;
    std::unique_ptr<AudioEncoder> encoder;
};

class AudioMixerEngine {
    DECLARE_LOGGER();

public:
    AudioMixerEngine();
    ~AudioMixerEngine();

    AudioMixerEngine(const AudioMixerEngine&) = delete;
    AudioMixerEngine& operator=(const AudioMixerEngine&) = delete;
    AudioMixerEngine(AudioMixerEngine&&) = delete;
    AudioMixerEngine& operator=(AudioMixerEngine&&) = delete;

    bool init(const std::string& domain,
              const std::string& label,
              VadCallback vadCb = nullptr);
    void deinit();

    void start();
    void stop();

    std::shared_ptr<AudioInputNode> addInput(const std::string& streamId,
                                             const std::string& ownerId,
                                             const std::string& codec);
    std::shared_ptr<AudioInputNode> getInput(const std::string& streamId);
    bool removeInput(const std::string& streamId);
    bool setInputActive(const std::string& streamId, bool active);

    std::string addOutput(const std::string& forWhom,
                          const std::string& codec,
                          const std::string& preferredId = "");
    bool removeOutput(const std::string& streamId);
    framedag_base::FrameSource* getOutputSource(const std::string& streamId);

    void enableVad(int periodMs);
    void resetVad();

    // Performs a single 20ms mix-minus cycle. Safe to invoke directly from tests.
    void mixOnce();

private:
    void mixerLoop();
    static uint8_t rmsToAudioLevel(double rms);
    static double computeRms(const int16_t* samples, size_t count);

    std::string m_domain;
    std::string m_label;
    VadCallback m_vadCallback;

    std::atomic<bool> m_initialized{false};
    std::atomic<bool> m_running{false};
    std::mutex m_loopMutex;
    std::condition_variable m_loopCv;
    std::jthread m_mixerThread;

    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<AudioInputNode>> m_inputs;
    std::unordered_map<std::string, std::shared_ptr<AudioMixOutputInfo>> m_outputs;
    uint32_t m_timestamp = 0;
    uint64_t m_nextOutputId = 1;

    // VAD state
    bool m_vadEnabled = false;
    int m_vadPeriodMs = 1000;
    int m_vadElapsedMs = 0;
    std::string m_lastActiveStreamId;
    std::unordered_map<std::string, double> m_vadPeakRms;
};

} // namespace framedag_audio

#endif // FRAMEDAG_AUDIO_MIXER_ENGINE_H_

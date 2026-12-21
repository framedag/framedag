// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include <gtest/gtest.h>

#include "AudioCodec.h"
#include "AudioMixerEngine.h"

namespace {

constexpr double kPi = 3.14159265358979323846;

std::vector<int16_t> makeSine48kStereo(double freqHz, double amplitude, int frames)
{
    std::vector<int16_t> pcm(static_cast<size_t>(frames) * owt_audio::kMixChannels);
    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(owt_audio::kMixSampleRate);
        const auto s = static_cast<int16_t>(amplitude * std::sin(2.0 * kPi * freqHz * t));
        pcm[static_cast<size_t>(i) * 2] = s;
        pcm[static_cast<size_t>(i) * 2 + 1] = s;
    }
    return pcm;
}

double calcRms(const std::vector<int16_t>& pcm)
{
    if (pcm.empty()) {
        return 0.0;
    }
    double sumSq = 0.0;
    for (int16_t s : pcm) {
        const double v = static_cast<double>(s);
        sumSq += v * v;
    }
    return std::sqrt(sumSq / static_cast<double>(pcm.size()));
}

class PcmCaptureSink final : public owt_base::FrameDestination {
public:
    void onFrame(const owt_base::Frame& frame) override
    {
        if (frame.format != owt_base::FRAME_FORMAT_PCM_48000_2 || !frame.payload ||
            frame.length == 0) {
            return;
        }
        const size_t n = frame.length / sizeof(int16_t);
        std::vector<int16_t> pcm(n);
        std::memcpy(pcm.data(), frame.payload, n * sizeof(int16_t));
        std::lock_guard<std::mutex> lock(m_mutex);
        m_frames.push_back(std::move(pcm));
    }

    size_t count() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_frames.size();
    }

    std::vector<int16_t> lastFrame() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_frames.empty() ? std::vector<int16_t>{} : m_frames.back();
    }

    void clear()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_frames.clear();
    }

private:
    mutable std::mutex m_mutex;
    std::vector<std::vector<int16_t>> m_frames;
};

} // namespace

TEST(AudioCodecTest, OpusAndG711RoundTrip)
{
    const auto input = makeSine48kStereo(440.0, 12000.0, owt_audio::kMixSamplesPerChannel);

    for (auto fmt : {owt_base::FRAME_FORMAT_OPUS,
                     owt_base::FRAME_FORMAT_PCMU,
                     owt_base::FRAME_FORMAT_PCMA}) {
        owt_audio::AudioEncoder enc;
        owt_audio::AudioDecoder dec;
        ASSERT_TRUE(enc.init(fmt)) << "enc init failed for " << owt_base::getFormatStr(fmt);
        ASSERT_TRUE(dec.init(fmt)) << "dec init failed for " << owt_base::getFormatStr(fmt);

        std::vector<uint8_t> encoded;
        std::vector<int16_t> decoded;
        // Opus benefits from 2 warm-up frames.
        for (int i = 0; i < 3; ++i) {
            ASSERT_TRUE(enc.encode(input.data(), owt_audio::kMixSamplesPerChannel, encoded));
            ASSERT_FALSE(encoded.empty());
            ASSERT_TRUE(dec.decode(encoded.data(), encoded.size(), decoded));
            ASSERT_EQ(decoded.size(), static_cast<size_t>(owt_audio::kMixInterleavedSamples));
        }
        EXPECT_GT(calcRms(decoded), 2000.0)
            << "decoded signal too quiet for " << owt_base::getFormatStr(fmt);
    }
}

TEST(AudioMixerEngineTest, MixMinusAndMuteAndVad)
{
    owt_audio::AudioMixerEngine mixer;
    std::mutex vadMutex;
    std::string lastVadStream;
    std::string lastVadOwner;
    std::atomic<int> vadCount{0};

    ASSERT_TRUE(mixer.init(
        "test-room",
        "mix-1",
        [&](const std::string& streamId, const std::string& owner, const std::string& /*codec*/) {
            std::lock_guard<std::mutex> lock(vadMutex);
            lastVadStream = streamId;
            lastVadOwner = owner;
            vadCount.fetch_add(1, std::memory_order_release);
        }));
    // Stop background thread so mixOnce() ticks deterministically in this unit test.
    mixer.stop();

    auto inA = mixer.addInput("inA", "alice", "pcm_48000_2");
    auto inB = mixer.addInput("inB", "bob", "pcm_48000_2");
    ASSERT_NE(inA, nullptr);
    ASSERT_NE(inB, nullptr);

    const std::string outRoom = mixer.addOutput("", "pcm_48000_2");
    const std::string outAlice = mixer.addOutput("alice", "pcm_48000_2");
    const std::string outBob = mixer.addOutput("bob", "pcm_48000_2");
    ASSERT_FALSE(outRoom.empty());
    ASSERT_FALSE(outAlice.empty());
    ASSERT_FALSE(outBob.empty());

    PcmCaptureSink sinkRoom, sinkAlice, sinkBob;
    mixer.getOutputSource(outRoom)->addAudioDestination(&sinkRoom);
    mixer.getOutputSource(outAlice)->addAudioDestination(&sinkAlice);
    mixer.getOutputSource(outBob)->addAudioDestination(&sinkBob);

    auto pcmA = makeSine48kStereo(440.0, 6000.0, owt_audio::kMixSamplesPerChannel);
    auto pcmB = makeSine48kStereo(880.0, 14000.0, owt_audio::kMixSamplesPerChannel);

    auto makePcmFrame = [](std::vector<int16_t>& pcm, uint32_t ts) {
        owt_base::Frame f{};
        f.format = owt_base::FRAME_FORMAT_PCM_48000_2;
        f.payload = reinterpret_cast<uint8_t*>(pcm.data());
        f.length = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
        f.timeStamp = ts;
        return f;
    };

    // 1. Both active: room output has combined signal; alice gets only bob; bob gets only alice.
    inA->onFrame(makePcmFrame(pcmA, 0));
    inB->onFrame(makePcmFrame(pcmB, 0));
    mixer.mixOnce();

    ASSERT_EQ(sinkRoom.count(), 1u);
    ASSERT_EQ(sinkAlice.count(), 1u);
    ASSERT_EQ(sinkBob.count(), 1u);
    EXPECT_GT(calcRms(sinkRoom.lastFrame()), 5000.0);
    EXPECT_GT(calcRms(sinkAlice.lastFrame()), 8000.0); // Bob's louder tone
    EXPECT_GT(calcRms(sinkBob.lastFrame()), 3000.0);   // Alice's quieter tone

    // 2. Mute Bob, feed Alice only: Alice's mix-minus output MUST be silence!
    sinkRoom.clear();
    sinkAlice.clear();
    sinkBob.clear();
    ASSERT_TRUE(mixer.setInputActive("inB", false));
    inA->onFrame(makePcmFrame(pcmA, 960));
    inB->onFrame(makePcmFrame(pcmB, 960)); // ignored while inactive
    mixer.mixOnce();

    ASSERT_EQ(sinkAlice.count(), 1u);
    ASSERT_EQ(sinkBob.count(), 1u);
    EXPECT_LT(calcRms(sinkAlice.lastFrame()), 10.0) << "Mix-minus failed: Alice heard herself!";
    EXPECT_GT(calcRms(sinkBob.lastFrame()), 3000.0);
    EXPECT_GT(calcRms(sinkRoom.lastFrame()), 3000.0);

    // 3. Enable VAD (60ms = 3 ticks), unmute Bob (louder than Alice) -> expect VAD = inB / bob.
    ASSERT_TRUE(mixer.setInputActive("inB", true));
    mixer.enableVad(60);
    for (int i = 0; i < 3; ++i) {
        inA->onFrame(makePcmFrame(pcmA, static_cast<uint32_t>((i + 2) * 960)));
        inB->onFrame(makePcmFrame(pcmB, static_cast<uint32_t>((i + 2) * 960)));
        mixer.mixOnce();
    }
    EXPECT_GE(vadCount.load(std::memory_order_acquire), 1);
    {
        std::lock_guard<std::mutex> lock(vadMutex);
        EXPECT_EQ(lastVadStream, "inB");
        EXPECT_EQ(lastVadOwner, "bob");
    }

    mixer.deinit();
}

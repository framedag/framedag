// Copyright (C) <2026> FrameDAG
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
    std::vector<int16_t> pcm(static_cast<size_t>(frames) * framedag_audio::kMixChannels);
    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(framedag_audio::kMixSampleRate);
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

class PcmCaptureSink final : public framedag_base::FrameDestination {
public:
    void onFrame(const framedag_base::Frame& frame) override
    {
        if (frame.format != framedag_base::FRAME_FORMAT_PCM_48000_2 || !frame.payload ||
            frame.length == 0) {
            return;
        }
        const size_t n = frame.length / sizeof(int16_t);
        std::vector<int16_t> pcm(n);
        std::memcpy(pcm.data(), frame.payload, n * sizeof(int16_t));
        std::scoped_lock lock(m_mutex);
        m_frames.push_back(std::move(pcm));
    }

    size_t count() const
    {
        std::scoped_lock lock(m_mutex);
        return m_frames.size();
    }

    std::vector<int16_t> lastFrame() const
    {
        std::scoped_lock lock(m_mutex);
        return m_frames.empty() ? std::vector<int16_t>{} : m_frames.back();
    }

    void clear()
    {
        std::scoped_lock lock(m_mutex);
        m_frames.clear();
    }

private:
    mutable std::mutex m_mutex;
    std::vector<std::vector<int16_t>> m_frames;
};

} // namespace

TEST(AudioCodecTest, OpusAndG711RoundTrip)
{
    const auto input = makeSine48kStereo(440.0, 12000.0, framedag_audio::kMixSamplesPerChannel);

    for (auto fmt : {framedag_base::FRAME_FORMAT_OPUS,
                     framedag_base::FRAME_FORMAT_PCMU,
                     framedag_base::FRAME_FORMAT_PCMA}) {
        framedag_audio::AudioEncoder enc;
        framedag_audio::AudioDecoder dec;
        ASSERT_TRUE(enc.init(fmt)) << "enc init failed for " << framedag_base::getFormatStr(fmt);
        ASSERT_TRUE(dec.init(fmt)) << "dec init failed for " << framedag_base::getFormatStr(fmt);

        std::vector<uint8_t> encoded;
        std::vector<int16_t> decoded;
        // Opus benefits from 2 warm-up frames.
        for (int i = 0; i < 3; ++i) {
            ASSERT_TRUE(enc.encode(input.data(), framedag_audio::kMixSamplesPerChannel, encoded));
            ASSERT_FALSE(encoded.empty());
            ASSERT_TRUE(dec.decode(encoded.data(), encoded.size(), decoded));
            ASSERT_EQ(decoded.size(), static_cast<size_t>(framedag_audio::kMixInterleavedSamples));
        }
        EXPECT_GT(calcRms(decoded), 2000.0)
            << "decoded signal too quiet for " << framedag_base::getFormatStr(fmt);
    }
}

TEST(AudioCodecTest, ParseMetadataAndPcmRoundTrip) {
    EXPECT_EQ(framedag_audio::parseAudioCodec("opus"), framedag_base::FRAME_FORMAT_OPUS);
    EXPECT_EQ(framedag_audio::parseAudioCodec("OPUS_48000_2"), framedag_base::FRAME_FORMAT_OPUS);
    EXPECT_EQ(framedag_audio::parseAudioCodec("pcmu"), framedag_base::FRAME_FORMAT_PCMU);
    EXPECT_EQ(framedag_audio::parseAudioCodec("PCMA"), framedag_base::FRAME_FORMAT_PCMA);
    EXPECT_EQ(framedag_audio::parseAudioCodec("pcm"), framedag_base::FRAME_FORMAT_PCM_48000_2);
    EXPECT_EQ(framedag_audio::parseAudioCodec("pcm_raw"), framedag_base::FRAME_FORMAT_PCM_48000_2);
    EXPECT_EQ(framedag_audio::parseAudioCodec("g722"), framedag_base::FRAME_FORMAT_G722_16000_1);
    EXPECT_EQ(framedag_audio::parseAudioCodec("g722_16000_2"), framedag_base::FRAME_FORMAT_G722_16000_2);
    EXPECT_EQ(framedag_audio::parseAudioCodec("aac"), framedag_base::FRAME_FORMAT_AAC);
    EXPECT_EQ(framedag_audio::parseAudioCodec("aac_48000_2"), framedag_base::FRAME_FORMAT_AAC_48000_2);
    EXPECT_EQ(framedag_audio::parseAudioCodec("ac3"), framedag_base::FRAME_FORMAT_AC3);
    EXPECT_EQ(framedag_audio::parseAudioCodec("bogus"), framedag_base::FRAME_FORMAT_UNKNOWN);

    EXPECT_EQ(framedag_audio::audioFormatToCodecString(framedag_base::FRAME_FORMAT_OPUS), "opus_48000_2");
    EXPECT_EQ(framedag_audio::audioFormatToCodecString(framedag_base::FRAME_FORMAT_PCMU), "pcmu");
    EXPECT_EQ(framedag_audio::audioFormatToCodecString(framedag_base::FRAME_FORMAT_PCMA), "pcma");
    EXPECT_EQ(framedag_audio::audioFormatToCodecString(framedag_base::FRAME_FORMAT_PCM_48000_2),
              "pcm_48000_2");
    EXPECT_EQ(framedag_audio::audioFormatToCodecString(framedag_base::FRAME_FORMAT_G722_16000_1),
              "g722_16000_1");
    EXPECT_EQ(framedag_audio::audioFormatToCodecString(framedag_base::FRAME_FORMAT_AAC), "aac");
    EXPECT_EQ(framedag_audio::audioFormatToCodecString(framedag_base::FRAME_FORMAT_UNKNOWN), "unknown");

    const auto supported = framedag_audio::supportedAudioCodecs();
    EXPECT_NE(std::find(supported.begin(), supported.end(), "opus_48000_2"), supported.end());
    EXPECT_NE(std::find(supported.begin(), supported.end(), "pcmu"), supported.end());

    const auto input = makeSine48kStereo(440.0, 12000.0, framedag_audio::kMixSamplesPerChannel);
    framedag_audio::AudioEncoder enc;
    framedag_audio::AudioDecoder dec;
    ASSERT_TRUE(enc.init(framedag_base::FRAME_FORMAT_PCM_48000_2));
    ASSERT_TRUE(dec.init(framedag_base::FRAME_FORMAT_PCM_48000_2));
    std::vector<uint8_t> encoded;
    std::vector<int16_t> decoded;
    ASSERT_TRUE(enc.encode(input.data(), framedag_audio::kMixSamplesPerChannel, encoded));
    EXPECT_EQ(encoded.size(), input.size() * sizeof(int16_t));
    ASSERT_TRUE(dec.decode(encoded.data(), encoded.size(), decoded));
    ASSERT_EQ(decoded.size(), input.size());
    EXPECT_EQ(std::memcmp(decoded.data(), input.data(), encoded.size()), 0);
}

TEST(AudioCodecTest, BoundaryInputsReinitAndOptionalCodecs) {
    framedag_audio::AudioEncoder enc;
    framedag_audio::AudioDecoder dec;
    std::vector<uint8_t> encoded;
    std::vector<int16_t> decoded;

    // Invalid formats and null/empty inputs.
    EXPECT_FALSE(enc.init(framedag_base::FRAME_FORMAT_UNKNOWN));
    EXPECT_FALSE(dec.init(framedag_base::FRAME_FORMAT_UNKNOWN));
    EXPECT_FALSE(enc.encode(nullptr, framedag_audio::kMixSamplesPerChannel, encoded));
    EXPECT_FALSE(enc.encode(nullptr, 0, encoded));
    EXPECT_FALSE(dec.decode(nullptr, 0, decoded));
    const uint8_t dummy[4] = {1, 2, 3, 4};
    EXPECT_FALSE(dec.decode(dummy, 0, decoded));

    // Re-init and close transitions.
    ASSERT_TRUE(enc.init(framedag_base::FRAME_FORMAT_OPUS, 0));
    EXPECT_TRUE(enc.isInitialized());
    enc.close();
    EXPECT_FALSE(enc.isInitialized());
    ASSERT_TRUE(enc.init(framedag_base::FRAME_FORMAT_OPUS, 32000));
    ASSERT_TRUE(dec.init(framedag_base::FRAME_FORMAT_OPUS, 0, 0));
    EXPECT_TRUE(dec.isInitialized());
    dec.close();
    EXPECT_FALSE(dec.isInitialized());

    // Extreme samples through G.711 saturate/clipping branches.
    std::vector<int16_t> extreme = makeSine48kStereo(1000.0, 32000.0,
                                                     framedag_audio::kMixSamplesPerChannel);
    for (size_t i = 0; i < extreme.size(); i += 16) {
        extreme[i] = (i % 32 == 0) ? 32767 : ((i % 32 == 16) ? -32768 : 0);
    }
    for (auto fmt : {framedag_base::FRAME_FORMAT_PCMU, framedag_base::FRAME_FORMAT_PCMA}) {
        ASSERT_TRUE(enc.init(fmt));
        ASSERT_TRUE(dec.init(fmt));
        ASSERT_TRUE(enc.encode(extreme.data(), framedag_audio::kMixSamplesPerChannel, encoded));
        EXPECT_FALSE(encoded.empty());
        ASSERT_TRUE(dec.decode(encoded.data(), encoded.size(), decoded));
        EXPECT_EQ(decoded.size(), static_cast<size_t>(framedag_audio::kMixInterleavedSamples));
    }

    // Optional FFmpeg-backed codecs: G722 mono/stereo and AAC if available.
    const auto supported = framedag_audio::supportedAudioCodecs();
    auto hasCodec = [&](const std::string& name) {
        return std::find(supported.begin(), supported.end(), name) != supported.end();
    };
    const auto input = makeSine48kStereo(330.0, 9000.0, framedag_audio::kMixSamplesPerChannel);
    auto exerciseFfmpegCodec = [&](framedag_base::FrameFormat fmt, const std::string& name) {
        if (!hasCodec(name)) return;
        ASSERT_TRUE(enc.init(fmt));
        ASSERT_TRUE(dec.init(fmt));
        bool produced = false;
        for (int i = 0; i < 12 && !produced; ++i) {
            std::vector<uint8_t> out;
            if (enc.encode(input.data(), framedag_audio::kMixSamplesPerChannel, out) && !out.empty()) {
                produced = true;
                std::vector<int16_t> pcm;
                ASSERT_TRUE(dec.decode(out.data(), out.size(), pcm));
                EXPECT_FALSE(pcm.empty());
            }
        }
        EXPECT_TRUE(produced) << "codec did not emit encoded data: " << name;
    };
    exerciseFfmpegCodec(framedag_base::FRAME_FORMAT_G722_16000_1, "g722_16000_1");
    exerciseFfmpegCodec(framedag_base::FRAME_FORMAT_G722_16000_2, "g722_16000_2");
    if (hasCodec("aac_48000_2")) {
        ASSERT_TRUE(enc.init(framedag_base::FRAME_FORMAT_AAC_48000_2));
        ASSERT_TRUE(dec.init(framedag_base::FRAME_FORMAT_AAC_48000_2));
        bool produced = false;
        for (int i = 0; i < 24 && !produced; ++i) {
            std::vector<uint8_t> out;
            if (enc.encode(input.data(), framedag_audio::kMixSamplesPerChannel, out) && !out.empty()) {
                produced = true;
                std::vector<int16_t> pcm;
                ASSERT_TRUE(dec.decode(out.data(), out.size(), pcm));
                EXPECT_FALSE(pcm.empty());
            }
        }
        EXPECT_TRUE(produced) << "aac encoder did not emit data";
    }

    // Decoder FFmpeg failure path with invalid packet bytes.
    ASSERT_TRUE(dec.init(framedag_base::FRAME_FORMAT_G722_16000_1));
    const uint8_t garbage[2] = {0xFF, 0xFF};
    (void)dec.decode(garbage, sizeof(garbage), decoded);
    enc.close();
    dec.close();
}

TEST(AudioMixerEngineTest, MixMinusAndMuteAndVad)
{
    framedag_audio::AudioMixerEngine mixer;
    std::mutex vadMutex;
    std::string lastVadStream;
    std::string lastVadOwner;
    std::atomic<int> vadCount{0};

    ASSERT_TRUE(mixer.init(
        "test-session",
        "mix-1",
        [&](const std::string& streamId, const std::string& owner, const std::string& /*codec*/) {
            std::scoped_lock lock(vadMutex);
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

    const std::string outMediaSession = mixer.addOutput("", "pcm_48000_2");
    const std::string outAlice = mixer.addOutput("alice", "pcm_48000_2");
    const std::string outBob = mixer.addOutput("bob", "pcm_48000_2");
    ASSERT_FALSE(outMediaSession.empty());
    ASSERT_FALSE(outAlice.empty());
    ASSERT_FALSE(outBob.empty());

    PcmCaptureSink sinkMediaSession, sinkAlice, sinkBob;
    mixer.getOutputSource(outMediaSession)->addAudioDestination(&sinkMediaSession);
    mixer.getOutputSource(outAlice)->addAudioDestination(&sinkAlice);
    mixer.getOutputSource(outBob)->addAudioDestination(&sinkBob);

    auto pcmA = makeSine48kStereo(440.0, 6000.0, framedag_audio::kMixSamplesPerChannel);
    auto pcmB = makeSine48kStereo(880.0, 14000.0, framedag_audio::kMixSamplesPerChannel);

    auto makePcmFrame = [](std::vector<int16_t>& pcm, uint32_t ts) {
        framedag_base::Frame f{};
        f.format = framedag_base::FRAME_FORMAT_PCM_48000_2;
        f.payload = reinterpret_cast<uint8_t*>(pcm.data());
        f.length = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
        f.timeStamp = ts;
        return f;
    };

    // 1. Both active: session output has combined signal; alice gets only bob; bob gets only alice.
    inA->onFrame(makePcmFrame(pcmA, 0));
    inB->onFrame(makePcmFrame(pcmB, 0));
    mixer.mixOnce();

    ASSERT_EQ(sinkMediaSession.count(), 1u);
    ASSERT_EQ(sinkAlice.count(), 1u);
    ASSERT_EQ(sinkBob.count(), 1u);
    EXPECT_GT(calcRms(sinkMediaSession.lastFrame()), 5000.0);
    EXPECT_GT(calcRms(sinkAlice.lastFrame()), 8000.0); // Bob's louder tone
    EXPECT_GT(calcRms(sinkBob.lastFrame()), 3000.0);   // Alice's quieter tone

    // 2. Mute Bob, feed Alice only: Alice's mix-minus output MUST be silence!
    sinkMediaSession.clear();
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
    EXPECT_GT(calcRms(sinkMediaSession.lastFrame()), 3000.0);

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
        std::scoped_lock lock(vadMutex);
        EXPECT_EQ(lastVadStream, "inB");
        EXPECT_EQ(lastVadOwner, "bob");
    }

    mixer.deinit();
}

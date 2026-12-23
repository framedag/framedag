// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_AUDIO_CODEC_H_
#define FRAMEDAG_AUDIO_CODEC_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <MediaFrameDefs.h>
#include <logger.h>

struct OpusDecoder;
struct OpusEncoder;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwrContext;

namespace framedag_audio {

constexpr int kMixSampleRate = 48000;
constexpr int kMixChannels = 2;
constexpr int kMixFrameMs = 20;
constexpr int kMixSamplesPerChannel = (kMixSampleRate * kMixFrameMs) / 1000; // 960
constexpr int kMixInterleavedSamples = kMixSamplesPerChannel * kMixChannels;  // 1920

[[nodiscard]] framedag_base::FrameFormat parseAudioCodec(std::string_view codec);
[[nodiscard]] std::string audioFormatToCodecString(framedag_base::FrameFormat format);
[[nodiscard]] std::vector<std::string> supportedAudioCodecs();

class AudioDecoder {
    DECLARE_LOGGER();

public:
    AudioDecoder();
    ~AudioDecoder();

    AudioDecoder(const AudioDecoder&) = delete;
    AudioDecoder& operator=(const AudioDecoder&) = delete;
    AudioDecoder(AudioDecoder&&) = delete;
    AudioDecoder& operator=(AudioDecoder&&) = delete;

    bool init(framedag_base::FrameFormat format,
              int sampleRate = kMixSampleRate,
              int channels = kMixChannels);
    void close();

    [[nodiscard]] framedag_base::FrameFormat format() const noexcept { return m_format; }
    [[nodiscard]] bool isInitialized() const noexcept { return m_initialized; }

    // Decodes an encoded audio packet into interleaved 48kHz stereo S16 PCM.
    bool decode(const uint8_t* data, size_t len, std::vector<int16_t>& pcmOut48kStereo);

private:
    bool initOpus();
    bool initFFmpeg(framedag_base::FrameFormat format, int sampleRate, int channels);
    bool decodeFFmpeg(const uint8_t* data, size_t len, std::vector<int16_t>& pcmOut48kStereo);

    framedag_base::FrameFormat m_format = framedag_base::FRAME_FORMAT_UNKNOWN;
    bool m_initialized = false;
    int m_sampleRate = kMixSampleRate;
    int m_channels = kMixChannels;

    // libopus backend
    OpusDecoder* m_opusDec = nullptr;

    // FFmpeg 6 backend (G722 / AAC / etc.)
    AVCodecContext* m_ffCtx = nullptr;
    AVFrame* m_ffFrame = nullptr;
    AVPacket* m_ffPkt = nullptr;
    SwrContext* m_swr = nullptr;
    int m_swrInRate = 0;
    int m_swrInChannels = 0;
    int m_swrInFmt = -1;
};

class AudioEncoder {
    DECLARE_LOGGER();

public:
    AudioEncoder();
    ~AudioEncoder();

    AudioEncoder(const AudioEncoder&) = delete;
    AudioEncoder& operator=(const AudioEncoder&) = delete;
    AudioEncoder(AudioEncoder&&) = delete;
    AudioEncoder& operator=(AudioEncoder&&) = delete;

    bool init(framedag_base::FrameFormat format, int bitrateBps = 64000);
    void close();

    [[nodiscard]] framedag_base::FrameFormat format() const noexcept { return m_format; }
    [[nodiscard]] bool isInitialized() const noexcept { return m_initialized; }

    // Encodes interleaved 48kHz stereo S16 PCM (typically kMixSamplesPerChannel = 960).
    bool encode(const int16_t* pcm48kStereo,
                size_t samplesPerChannel,
                std::vector<uint8_t>& encodedOut);

private:
    bool initOpus(int bitrateBps);
    bool initFFmpeg(framedag_base::FrameFormat format, int bitrateBps);
    bool encodeFFmpeg(const int16_t* pcm48kStereo,
                      size_t samplesPerChannel,
                      std::vector<uint8_t>& encodedOut);

    framedag_base::FrameFormat m_format = framedag_base::FRAME_FORMAT_UNKNOWN;
    bool m_initialized = false;

    // libopus backend
    OpusEncoder* m_opusEnc = nullptr;

    // FFmpeg 6 backend
    AVCodecContext* m_ffCtx = nullptr;
    AVFrame* m_ffFrame = nullptr;
    AVPacket* m_ffPkt = nullptr;
    SwrContext* m_swr = nullptr;
    std::vector<int16_t> m_ffPcmFifo;
    int64_t m_pts = 0;
};

} // namespace framedag_audio

#endif // FRAMEDAG_AUDIO_CODEC_H_

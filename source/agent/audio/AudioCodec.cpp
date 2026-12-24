// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "AudioCodec.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ranges>
#include <string_view>

#include <opus/opus.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

namespace framedag_audio {

DEFINE_LOGGER(AudioDecoder, "framedag.AudioDecoder");
DEFINE_LOGGER(AudioEncoder, "framedag.AudioEncoder");

namespace {

constexpr int kG711SampleRate = 8000;
constexpr int kG711Ratio = kMixSampleRate / kG711SampleRate; // 6

std::string toLower(std::string_view s)
{
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

// ITU-T G.711 mu-law conversion
uint8_t linearToUlaw(int16_t sample)
{
    constexpr int kBias = 0x84;
    constexpr int kClip = 32635;

    int pcm = static_cast<int>(sample);
    int mask = 0xFF;
    if (pcm < 0) {
        pcm = -pcm;
        mask = 0x7F;
    }
    if (pcm > kClip) {
        pcm = kClip;
    }
    pcm += kBias;

    int seg = 7;
    for (int thresh = 0x4000; seg > 0 && !(pcm & thresh); --seg, thresh >>= 1) {
    }
    int mant = (pcm >> (seg + 3)) & 0x0F;
    return static_cast<uint8_t>(((seg << 4) | mant) ^ mask);
}

int16_t ulawToLinear(uint8_t uval)
{
    uval = static_cast<uint8_t>(~uval);
    int t = ((uval & 0x0F) << 3) + 0x84;
    t <<= ((uval & 0x70) >> 4);
    return static_cast<int16_t>((uval & 0x80) ? (0x84 - t) : (t - 0x84));
}

// ITU-T G.711 A-law conversion
uint8_t linearToAlaw(int16_t sample)
{
    int pcm = static_cast<int>(sample);
    int mask = 0xD5;
    if (pcm < 0) {
        pcm = (-pcm) - 1;
        mask = 0x55;
    }
    if (pcm > 32767) {
        pcm = 32767;
    }

    int seg = 7;
    for (int thresh = 0x4000; seg > 0 && !(pcm & thresh); --seg, thresh >>= 1) {
    }
    int aval;
    if (seg == 0) {
        aval = (pcm >> 4) & 0x0F;
    } else {
        aval = (seg << 4) | ((pcm >> (seg + 3)) & 0x0F);
    }
    return static_cast<uint8_t>(aval ^ mask);
}

int16_t alawToLinear(uint8_t aval)
{
    aval ^= 0x55;
    int t = (aval & 0x0F) << 4;
    int seg = (aval & 0x70) >> 4;
    switch (seg) {
        case 0:
            t += 8;
            break;
        case 1:
            t += 0x108;
            break;
        default:
            t += 0x108;
            t <<= (seg - 1);
            break;
    }
    return static_cast<int16_t>((aval & 0x80) ? t : -t);
}

AVCodecID toFFmpegAudioCodecId(framedag_base::FrameFormat format)
{
    switch (format) {
        case framedag_base::FRAME_FORMAT_G722_16000_1:
        case framedag_base::FRAME_FORMAT_G722_16000_2:
            return AV_CODEC_ID_ADPCM_G722;
        case framedag_base::FRAME_FORMAT_AAC:
        case framedag_base::FRAME_FORMAT_AAC_48000_2:
            return AV_CODEC_ID_AAC;
        case framedag_base::FRAME_FORMAT_AC3:
            return AV_CODEC_ID_AC3;
        default:
            return AV_CODEC_ID_NONE;
    }
}

void upsample8kMonoTo48kStereo(const std::vector<int16_t>& mono8k,
                               std::vector<int16_t>& out48kStereo)
{
    const size_t n = mono8k.size();
    out48kStereo.resize(n * kG711Ratio * kMixChannels);
    for (size_t i = 0; i < n; ++i) {
        const int32_t s0 = mono8k[i];
        const int32_t s1 = (i + 1 < n) ? mono8k[i + 1] : s0;
        for (int k = 0; k < kG711Ratio; ++k) {
            const int16_t v = static_cast<int16_t>(
                s0 + ((s1 - s0) * k) / kG711Ratio);
            const size_t idx = (i * kG711Ratio + static_cast<size_t>(k)) * 2;
            out48kStereo[idx] = v;
            out48kStereo[idx + 1] = v;
        }
    }
}

void downsample48kStereoTo8kMono(const int16_t* pcm48kStereo,
                                 size_t samplesPerChannel,
                                 std::vector<int16_t>& out8kMono)
{
    const size_t outSamples = samplesPerChannel / kG711Ratio;
    out8kMono.resize(outSamples);
    for (size_t i = 0; i < outSamples; ++i) {
        int32_t acc = 0;
        const size_t base = i * kG711Ratio * kMixChannels;
        for (int k = 0; k < kG711Ratio * kMixChannels; ++k) {
            acc += pcm48kStereo[base + static_cast<size_t>(k)];
        }
        acc /= (kG711Ratio * kMixChannels);
        acc = std::clamp(acc, -32768, 32767);
        out8kMono[i] = static_cast<int16_t>(acc);
    }
}

} // namespace

framedag_base::FrameFormat parseAudioCodec(std::string_view codec)
{
    const std::string lower = toLower(codec);
    if (lower == "opus" || lower == "opus_48000_2") {
        return framedag_base::FRAME_FORMAT_OPUS;
    }
    if (lower == "pcmu") {
        return framedag_base::FRAME_FORMAT_PCMU;
    }
    if (lower == "pcma") {
        return framedag_base::FRAME_FORMAT_PCMA;
    }
    if (lower == "pcm_48000_2" || lower == "pcm_raw" || lower == "pcm") {
        return framedag_base::FRAME_FORMAT_PCM_48000_2;
    }
    if (lower == "g722_16000_1" || lower == "g722") {
        return framedag_base::FRAME_FORMAT_G722_16000_1;
    }
    if (lower == "g722_16000_2") {
        return framedag_base::FRAME_FORMAT_G722_16000_2;
    }
    if (lower == "aac") {
        return framedag_base::FRAME_FORMAT_AAC;
    }
    if (lower == "aac_48000_2") {
        return framedag_base::FRAME_FORMAT_AAC_48000_2;
    }
    if (lower == "ac3") {
        return framedag_base::FRAME_FORMAT_AC3;
    }
    return framedag_base::FRAME_FORMAT_UNKNOWN;
}

std::string audioFormatToCodecString(framedag_base::FrameFormat format)
{
    switch (format) {
        case framedag_base::FRAME_FORMAT_OPUS:
            return "opus_48000_2";
        case framedag_base::FRAME_FORMAT_PCMU:
            return "pcmu";
        case framedag_base::FRAME_FORMAT_PCMA:
            return "pcma";
        case framedag_base::FRAME_FORMAT_PCM_48000_2:
            return "pcm_48000_2";
        case framedag_base::FRAME_FORMAT_G722_16000_1:
            return "g722_16000_1";
        case framedag_base::FRAME_FORMAT_G722_16000_2:
            return "g722_16000_2";
        case framedag_base::FRAME_FORMAT_AAC:
            return "aac";
        case framedag_base::FRAME_FORMAT_AAC_48000_2:
            return "aac_48000_2";
        case framedag_base::FRAME_FORMAT_AC3:
            return "ac3";
        default:
            return "unknown";
    }
}

std::vector<std::string> supportedAudioCodecs()
{
    std::vector<std::string> codecs = {
        "opus_48000_2",
        "pcmu",
        "pcma",
        "pcm_48000_2",
    };
    codecs.reserve(8);
    // FFmpeg's ADPCM G722 codec is mono-only; stereo G722 cannot be opened by
    // the FFmpeg backend, so do not advertise it as a supported transcode codec.
    if (avcodec_find_decoder(AV_CODEC_ID_ADPCM_G722) &&
        avcodec_find_encoder(AV_CODEC_ID_ADPCM_G722)) {
        codecs.emplace_back("g722_16000_1");
    }
    if (avcodec_find_decoder(AV_CODEC_ID_AAC) &&
        avcodec_find_encoder(AV_CODEC_ID_AAC)) {
        codecs.emplace_back("aac_48000_2");
    }
    return codecs;
}

// ---------- AudioDecoder ----------

AudioDecoder::AudioDecoder() = default;

AudioDecoder::~AudioDecoder()
{
    close();
}

void AudioDecoder::close()
{
    if (m_opusDec) {
        opus_decoder_destroy(m_opusDec);
        m_opusDec = nullptr;
    }
    if (m_swr) {
        swr_free(&m_swr);
    }
    if (m_ffPkt) {
        av_packet_free(&m_ffPkt);
    }
    if (m_ffFrame) {
        av_frame_free(&m_ffFrame);
    }
    if (m_ffCtx) {
        avcodec_free_context(&m_ffCtx);
    }
    m_swrInRate = 0;
    m_swrInChannels = 0;
    m_swrInFmt = -1;
    m_initialized = false;
    m_format = framedag_base::FRAME_FORMAT_UNKNOWN;
}

bool AudioDecoder::init(framedag_base::FrameFormat format, int sampleRate, int channels)
{
    close();
    m_format = format;
    m_sampleRate = sampleRate > 0 ? sampleRate : kMixSampleRate;
    m_channels = channels > 0 ? channels : kMixChannels;

    switch (format) {
        case framedag_base::FRAME_FORMAT_OPUS:
            return initOpus();
        case framedag_base::FRAME_FORMAT_PCM_48000_2:
        case framedag_base::FRAME_FORMAT_PCMU:
        case framedag_base::FRAME_FORMAT_PCMA:
            m_initialized = true;
            return true;
        default:
            return initFFmpeg(format, m_sampleRate, m_channels);
    }
}

bool AudioDecoder::initOpus()
{
    int err = OPUS_OK;
    m_opusDec = opus_decoder_create(kMixSampleRate, kMixChannels, &err);
    if (err != OPUS_OK || !m_opusDec) {
        ELOG_ERROR("opus_decoder_create failed: %s", opus_strerror(err));
        m_opusDec = nullptr;
        return false;
    }
    m_initialized = true;
    return true;
}

bool AudioDecoder::initFFmpeg(framedag_base::FrameFormat format, int sampleRate, int channels)
{
    const AVCodecID codecId = toFFmpegAudioCodecId(format);
    if (codecId == AV_CODEC_ID_NONE) {
        ELOG_ERROR("Unsupported audio decoder format: %s", framedag_base::getFormatStr(format));
        return false;
    }
    const AVCodec* dec = avcodec_find_decoder(codecId);
    if (!dec) {
        ELOG_ERROR("FFmpeg audio decoder not found for %s", avcodec_get_name(codecId));
        return false;
    }
    m_ffCtx = avcodec_alloc_context3(dec);
    if (!m_ffCtx) {
        return false;
    }
    if (codecId == AV_CODEC_ID_ADPCM_G722) {
        m_ffCtx->sample_rate = 16000;
#if LIBAVUTIL_VERSION_MAJOR >= 57
        av_channel_layout_default(&m_ffCtx->ch_layout,
                                  format == framedag_base::FRAME_FORMAT_G722_16000_2 ? 2 : 1);
#else
        const int ch = format == framedag_base::FRAME_FORMAT_G722_16000_2 ? 2 : 1;
        m_ffCtx->channels = ch;
        m_ffCtx->channel_layout = av_get_default_channel_layout(ch);
#endif
    } else {
        m_ffCtx->sample_rate = sampleRate;
#if LIBAVUTIL_VERSION_MAJOR >= 57
        av_channel_layout_default(&m_ffCtx->ch_layout, channels);
#else
        m_ffCtx->channels = channels;
        m_ffCtx->channel_layout = av_get_default_channel_layout(channels);
#endif
    }
    if (avcodec_open2(m_ffCtx, dec, nullptr) < 0) {
        ELOG_ERROR("avcodec_open2 failed for %s", dec->name);
        close();
        return false;
    }
    m_ffFrame = av_frame_alloc();
    m_ffPkt = av_packet_alloc();
    if (!m_ffFrame || !m_ffPkt) {
        close();
        return false;
    }
    m_format = format;
    m_initialized = true;
    return true;
}

bool AudioDecoder::decode(const uint8_t* data, size_t len, std::vector<int16_t>& pcmOut48kStereo)
{
    pcmOut48kStereo.clear();
    if (!m_initialized || !data || len == 0) {
        return false;
    }

    switch (m_format) {
        case framedag_base::FRAME_FORMAT_OPUS: {
            constexpr int kMaxOpusSamplesPerCh = 5760; // 120ms @ 48kHz
            pcmOut48kStereo.resize(kMaxOpusSamplesPerCh * kMixChannels);
            const int decoded = opus_decode(
                m_opusDec,
                data,
                static_cast<opus_int32>(len),
                pcmOut48kStereo.data(),
                kMaxOpusSamplesPerCh,
                0);
            if (decoded < 0) {
                ELOG_WARN("opus_decode failed: %s", opus_strerror(decoded));
                pcmOut48kStereo.clear();
                return false;
            }
            pcmOut48kStereo.resize(static_cast<size_t>(decoded) * kMixChannels);
            return decoded > 0;
        }
        case framedag_base::FRAME_FORMAT_PCM_48000_2: {
            const size_t numSamples = len / sizeof(int16_t);
            pcmOut48kStereo.resize(numSamples);
            std::memcpy(pcmOut48kStereo.data(), data, numSamples * sizeof(int16_t));
            return numSamples > 0;
        }
        case framedag_base::FRAME_FORMAT_PCMU: {
            std::vector<int16_t> mono(len);
            for (size_t i = 0; i < len; ++i) {
                mono[i] = ulawToLinear(data[i]);
            }
            upsample8kMonoTo48kStereo(mono, pcmOut48kStereo);
            return !pcmOut48kStereo.empty();
        }
        case framedag_base::FRAME_FORMAT_PCMA: {
            std::vector<int16_t> mono(len);
            for (size_t i = 0; i < len; ++i) {
                mono[i] = alawToLinear(data[i]);
            }
            upsample8kMonoTo48kStereo(mono, pcmOut48kStereo);
            return !pcmOut48kStereo.empty();
        }
        default:
            return decodeFFmpeg(data, len, pcmOut48kStereo);
    }
}

bool AudioDecoder::decodeFFmpeg(const uint8_t* data, size_t len, std::vector<int16_t>& pcmOut48kStereo)
{
    if (!m_ffCtx || !m_ffFrame || !m_ffPkt) {
        return false;
    }
    av_packet_unref(m_ffPkt);
    if (av_new_packet(m_ffPkt, static_cast<int>(len)) < 0) {
        return false;
    }
    std::memcpy(m_ffPkt->data, data, len);

    int ret = avcodec_send_packet(m_ffCtx, m_ffPkt);
    av_packet_unref(m_ffPkt);
    if (ret < 0) {
        return false;
    }

    while (true) {
        ret = avcodec_receive_frame(m_ffCtx, m_ffFrame);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF || ret < 0) {
            break;
        }
        const int inRate = m_ffFrame->sample_rate > 0 ? m_ffFrame->sample_rate : m_ffCtx->sample_rate;
#if LIBAVUTIL_VERSION_MAJOR >= 57
        const int inChannels = m_ffFrame->ch_layout.nb_channels > 0
                                   ? m_ffFrame->ch_layout.nb_channels
                                   : m_ffCtx->ch_layout.nb_channels;
#else
        const int inChannels = m_ffFrame->channels > 0 ? m_ffFrame->channels : m_ffCtx->channels;
#endif
        if (!m_swr || m_swrInRate != inRate || m_swrInChannels != inChannels ||
            m_swrInFmt != m_ffFrame->format) {
            if (m_swr) {
                swr_free(&m_swr);
            }
#if LIBAVUTIL_VERSION_MAJOR >= 57
            AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;
            AVChannelLayout inLayout{};
            if (m_ffFrame->ch_layout.nb_channels > 0) {
                av_channel_layout_copy(&inLayout, &m_ffFrame->ch_layout);
            } else {
                av_channel_layout_default(&inLayout, inChannels);
            }
            ret = swr_alloc_set_opts2(
                &m_swr,
                &outLayout, AV_SAMPLE_FMT_S16, kMixSampleRate,
                &inLayout, static_cast<AVSampleFormat>(m_ffFrame->format), inRate,
                0, nullptr);
            av_channel_layout_uninit(&inLayout);
            if (ret < 0 || !m_swr || swr_init(m_swr) < 0) {
#else
            const int64_t outLayout = av_get_default_channel_layout(2);
            const int64_t inLayout = m_ffFrame->channel_layout > 0
                                         ? static_cast<int64_t>(m_ffFrame->channel_layout)
                                         : av_get_default_channel_layout(inChannels);
            m_swr = swr_alloc_set_opts(m_swr,
                                       outLayout, AV_SAMPLE_FMT_S16, kMixSampleRate,
                                       inLayout, static_cast<AVSampleFormat>(m_ffFrame->format), inRate,
                                       0, nullptr);
            if (!m_swr || swr_init(m_swr) < 0) {
#endif
                if (m_swr) {
                    swr_free(&m_swr);
                }
                av_frame_unref(m_ffFrame);
                return false;
            }
            m_swrInRate = inRate;
            m_swrInChannels = inChannels;
            m_swrInFmt = m_ffFrame->format;
        }

        const int outCap = swr_get_out_samples(m_swr, m_ffFrame->nb_samples) + 32;
        std::vector<int16_t> chunk(static_cast<size_t>(outCap) * kMixChannels);
        uint8_t* outPtrs[1] = {reinterpret_cast<uint8_t*>(chunk.data())};
        const int converted = swr_convert(
            m_swr,
            outPtrs,
            outCap,
            const_cast<const uint8_t**>(m_ffFrame->data),
            m_ffFrame->nb_samples);
        av_frame_unref(m_ffFrame);
        if (converted > 0) {
            chunk.resize(static_cast<size_t>(converted) * kMixChannels);
            pcmOut48kStereo.insert(pcmOut48kStereo.end(), chunk.begin(), chunk.end());
        }
    }
    return !pcmOut48kStereo.empty();
}

// ---------- AudioEncoder ----------

AudioEncoder::AudioEncoder() = default;

AudioEncoder::~AudioEncoder()
{
    close();
}

void AudioEncoder::close()
{
    if (m_opusEnc) {
        opus_encoder_destroy(m_opusEnc);
        m_opusEnc = nullptr;
    }
    if (m_swr) {
        swr_free(&m_swr);
    }
    if (m_ffPkt) {
        av_packet_free(&m_ffPkt);
    }
    if (m_ffFrame) {
        av_frame_free(&m_ffFrame);
    }
    if (m_ffCtx) {
        avcodec_free_context(&m_ffCtx);
    }
    m_ffPcmFifo.clear();
    m_pts = 0;
    m_initialized = false;
    m_format = framedag_base::FRAME_FORMAT_UNKNOWN;
}

bool AudioEncoder::init(framedag_base::FrameFormat format, int bitrateBps)
{
    close();
    m_format = format;
    switch (format) {
        case framedag_base::FRAME_FORMAT_OPUS:
            return initOpus(bitrateBps);
        case framedag_base::FRAME_FORMAT_PCM_48000_2:
        case framedag_base::FRAME_FORMAT_PCMU:
        case framedag_base::FRAME_FORMAT_PCMA:
            m_initialized = true;
            return true;
        default:
            return initFFmpeg(format, bitrateBps);
    }
}

bool AudioEncoder::initOpus(int bitrateBps)
{
    int err = OPUS_OK;
    m_opusEnc = opus_encoder_create(kMixSampleRate, kMixChannels, OPUS_APPLICATION_VOIP, &err);
    if (err != OPUS_OK || !m_opusEnc) {
        ELOG_ERROR("opus_encoder_create failed: %s", opus_strerror(err));
        m_opusEnc = nullptr;
        return false;
    }
    opus_encoder_ctl(m_opusEnc, OPUS_SET_BITRATE(bitrateBps > 0 ? bitrateBps : 64000));
    opus_encoder_ctl(m_opusEnc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    m_initialized = true;
    return true;
}

bool AudioEncoder::initFFmpeg(framedag_base::FrameFormat format, int bitrateBps)
{
    const AVCodecID codecId = toFFmpegAudioCodecId(format);
    if (codecId == AV_CODEC_ID_NONE) {
        ELOG_ERROR("Unsupported audio encoder format: %s", framedag_base::getFormatStr(format));
        return false;
    }
    const AVCodec* enc = avcodec_find_encoder(codecId);
    if (!enc) {
        ELOG_ERROR("FFmpeg audio encoder not found for %s", avcodec_get_name(codecId));
        return false;
    }
    m_ffCtx = avcodec_alloc_context3(enc);
    if (!m_ffCtx) {
        return false;
    }
    m_ffCtx->sample_fmt = enc->sample_fmts ? enc->sample_fmts[0] : AV_SAMPLE_FMT_FLTP;
    if (codecId == AV_CODEC_ID_ADPCM_G722) {
        m_ffCtx->sample_rate = 16000;
#if LIBAVUTIL_VERSION_MAJOR >= 57
        av_channel_layout_default(&m_ffCtx->ch_layout,
                                  format == framedag_base::FRAME_FORMAT_G722_16000_2 ? 2 : 1);
#else
        const int ch = format == framedag_base::FRAME_FORMAT_G722_16000_2 ? 2 : 1;
        m_ffCtx->channels = ch;
        m_ffCtx->channel_layout = av_get_default_channel_layout(ch);
#endif
    } else {
        m_ffCtx->sample_rate = kMixSampleRate;
#if LIBAVUTIL_VERSION_MAJOR >= 57
        av_channel_layout_default(&m_ffCtx->ch_layout, kMixChannels);
#else
        m_ffCtx->channels = kMixChannels;
        m_ffCtx->channel_layout = av_get_default_channel_layout(kMixChannels);
#endif
        m_ffCtx->bit_rate = bitrateBps > 0 ? bitrateBps : 96000;
    }
    if (avcodec_open2(m_ffCtx, enc, nullptr) < 0) {
        ELOG_ERROR("avcodec_open2 failed for encoder %s", enc->name);
        close();
        return false;
    }

#if LIBAVUTIL_VERSION_MAJOR >= 57
    AVChannelLayout inLayout = AV_CHANNEL_LAYOUT_STEREO;
    int ret = swr_alloc_set_opts2(
        &m_swr,
        &m_ffCtx->ch_layout, m_ffCtx->sample_fmt, m_ffCtx->sample_rate,
        &inLayout, AV_SAMPLE_FMT_S16, kMixSampleRate,
        0, nullptr);
    if (ret < 0 || !m_swr || swr_init(m_swr) < 0) {
#else
    m_swr = swr_alloc_set_opts(
        nullptr,
        static_cast<int64_t>(m_ffCtx->channel_layout), m_ffCtx->sample_fmt, m_ffCtx->sample_rate,
        av_get_default_channel_layout(2), AV_SAMPLE_FMT_S16, kMixSampleRate,
        0, nullptr);
    if (!m_swr || swr_init(m_swr) < 0) {
#endif
        close();
        return false;
    }

    m_ffFrame = av_frame_alloc();
    m_ffPkt = av_packet_alloc();
    if (!m_ffFrame || !m_ffPkt) {
        close();
        return false;
    }
    m_ffFrame->format = m_ffCtx->sample_fmt;
    m_ffFrame->sample_rate = m_ffCtx->sample_rate;
#if LIBAVUTIL_VERSION_MAJOR >= 57
    av_channel_layout_copy(&m_ffFrame->ch_layout, &m_ffCtx->ch_layout);
#else
    m_ffFrame->channels = m_ffCtx->channels;
    m_ffFrame->channel_layout = m_ffCtx->channel_layout;
#endif
    m_ffFrame->nb_samples = m_ffCtx->frame_size > 0 ? m_ffCtx->frame_size : 320;
    if (av_frame_get_buffer(m_ffFrame, 0) < 0) {
        close();
        return false;
    }

    m_format = format;
    m_initialized = true;
    return true;
}

bool AudioEncoder::encode(const int16_t* pcm48kStereo,
                          size_t samplesPerChannel,
                          std::vector<uint8_t>& encodedOut)
{
    encodedOut.clear();
    if (!m_initialized || !pcm48kStereo || samplesPerChannel == 0) {
        return false;
    }

    switch (m_format) {
        case framedag_base::FRAME_FORMAT_OPUS: {
            encodedOut.resize(4000);
            const opus_int32 nbytes = opus_encode(
                m_opusEnc,
                pcm48kStereo,
                static_cast<int>(samplesPerChannel),
                encodedOut.data(),
                static_cast<opus_int32>(encodedOut.size()));
            if (nbytes < 0) {
                ELOG_WARN("opus_encode failed: %s", opus_strerror(nbytes));
                encodedOut.clear();
                return false;
            }
            encodedOut.resize(static_cast<size_t>(nbytes));
            return nbytes > 0;
        }
        case framedag_base::FRAME_FORMAT_PCM_48000_2: {
            const size_t bytes = samplesPerChannel * kMixChannels * sizeof(int16_t);
            encodedOut.resize(bytes);
            std::memcpy(encodedOut.data(), pcm48kStereo, bytes);
            return true;
        }
        case framedag_base::FRAME_FORMAT_PCMU: {
            std::vector<int16_t> mono;
            downsample48kStereoTo8kMono(pcm48kStereo, samplesPerChannel, mono);
            encodedOut.resize(mono.size());
            for (size_t i = 0; i < mono.size(); ++i) {
                encodedOut[i] = linearToUlaw(mono[i]);
            }
            return !encodedOut.empty();
        }
        case framedag_base::FRAME_FORMAT_PCMA: {
            std::vector<int16_t> mono;
            downsample48kStereoTo8kMono(pcm48kStereo, samplesPerChannel, mono);
            encodedOut.resize(mono.size());
            for (size_t i = 0; i < mono.size(); ++i) {
                encodedOut[i] = linearToAlaw(mono[i]);
            }
            return !encodedOut.empty();
        }
        default:
            return encodeFFmpeg(pcm48kStereo, samplesPerChannel, encodedOut);
    }
}

bool AudioEncoder::encodeFFmpeg(const int16_t* pcm48kStereo,
                                size_t samplesPerChannel,
                                std::vector<uint8_t>& encodedOut)
{
    if (!m_ffCtx || !m_ffFrame || !m_ffPkt || !m_swr) {
        return false;
    }
    const size_t inSamples = samplesPerChannel * kMixChannels;
    m_ffPcmFifo.insert(m_ffPcmFifo.end(), pcm48kStereo, pcm48kStereo + inSamples);

    const int targetOut = m_ffFrame->nb_samples;
    const size_t neededInPerCh =
        static_cast<size_t>((static_cast<int64_t>(targetOut) * kMixSampleRate +
                             m_ffCtx->sample_rate - 1) /
                            m_ffCtx->sample_rate);
    const size_t neededInSamples = neededInPerCh * kMixChannels;
    if (m_ffPcmFifo.size() < neededInSamples) {
        return false;
    }

    if (av_frame_make_writable(m_ffFrame) < 0) {
        return false;
    }
    const uint8_t* inPtrs[1] = {reinterpret_cast<const uint8_t*>(m_ffPcmFifo.data())};
    const int converted = swr_convert(
        m_swr,
        m_ffFrame->data,
        targetOut,
        inPtrs,
        static_cast<int>(neededInPerCh));
    m_ffPcmFifo.erase(m_ffPcmFifo.begin(),
                      m_ffPcmFifo.begin() + static_cast<std::ptrdiff_t>(neededInSamples));
    if (converted <= 0) {
        return false;
    }
    m_ffFrame->pts = m_pts;
    m_pts += converted;

    if (avcodec_send_frame(m_ffCtx, m_ffFrame) < 0) {
        return false;
    }
    while (true) {
        const int ret = avcodec_receive_packet(m_ffCtx, m_ffPkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF || ret < 0) {
            break;
        }
        if (m_ffPkt->size > 0) {
            encodedOut.insert(encodedOut.end(),
                              m_ffPkt->data,
                              m_ffPkt->data + m_ffPkt->size);
        }
        av_packet_unref(m_ffPkt);
    }
    return !encodedOut.empty();
}

} // namespace framedag_audio

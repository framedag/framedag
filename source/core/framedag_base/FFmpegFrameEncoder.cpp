// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "FFmpegFrameEncoder.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ranges>
#include <string_view>
#include <vector>

extern "C" {
#include <libavutil/opt.h>
}

namespace framedag_base {

DEFINE_LOGGER(FFmpegFrameEncoder, "framedag.FFmpegFrameEncoder");

namespace {

struct EncodedPacketCopy {
    std::vector<uint8_t> data;
    uint32_t timestamp = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    bool isKeyFrame = false;
};

} // namespace

HwAccelMode FFmpegFrameEncoder::detectHwAccelModeFromEnv()
{
    const char* env = std::getenv("FRAMEDAG_HW_ACCEL");
    if (!env || !*env) {
        return HwAccelMode::SoftwareOnly;
    }
    std::string mode(env);
    std::ranges::transform(mode, mode.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (mode == "auto") return HwAccelMode::Auto;
    if (mode == "vaapi") return HwAccelMode::Vaapi;
    if (mode == "nvenc") return HwAccelMode::Nvenc;
    return HwAccelMode::SoftwareOnly;
}

std::vector<const AVCodec*> FFmpegFrameEncoder::findEncoderCandidates(FrameFormat format,
                                                                      HwAccelMode mode)
{
    std::vector<const char*> names;
    AVCodecID fallbackId = AV_CODEC_ID_NONE;
    const bool allowGpl = gplEncodersAllowed();
    auto isGplEncoder = [](const char* name) {
        const std::string_view n(name ? name : "");
        return n == "libx264" || n == "libx264rgb" || n == "libx265" ||
               n == "libx265rgb";
    };

    auto appendHw = [&](std::initializer_list<const char*> nvencNames,
                        std::initializer_list<const char*> vaapiNames) {
        if (mode == HwAccelMode::Nvenc || mode == HwAccelMode::Auto) {
            for (const char* n : nvencNames) names.push_back(n);
        }
        if (mode == HwAccelMode::Vaapi || mode == HwAccelMode::Auto) {
            for (const char* n : vaapiNames) names.push_back(n);
        }
    };

    switch (format) {
        case FRAME_FORMAT_VP8:
            appendHw({}, {"vp8_vaapi"});
            names.push_back("libvpx");
            fallbackId = AV_CODEC_ID_VP8;
            break;
        case FRAME_FORMAT_VP9:
            appendHw({}, {"vp9_vaapi"});
            names.push_back("libvpx-vp9");
            fallbackId = AV_CODEC_ID_VP9;
            break;
        case FRAME_FORMAT_H264:
            appendHw({"h264_nvenc"}, {"h264_vaapi"});
            names.push_back("libopenh264");
            if (allowGpl) names.push_back("libx264");
            fallbackId = AV_CODEC_ID_H264;
            break;
        case FRAME_FORMAT_H265:
            appendHw({"hevc_nvenc"}, {"hevc_vaapi"});
            names.push_back("libkvazaar");
            if (allowGpl) names.push_back("libx265");
            fallbackId = AV_CODEC_ID_HEVC;
            break;
        case FRAME_FORMAT_AV1:
            appendHw({"av1_nvenc"}, {"av1_vaapi"});
            names.push_back("libaom-av1");
            names.push_back("libsvtav1");
            fallbackId = AV_CODEC_ID_AV1;
            break;
        default:
            return {};
    }

    std::vector<const AVCodec*> result;
    for (const char* name : names) {
        if (!allowGpl && isGplEncoder(name)) {
            continue;
        }
        if (const AVCodec* codec = avcodec_find_encoder_by_name(name)) {
            if (!allowGpl && isGplEncoder(codec->name)) {
                continue;
            }
            if (std::ranges::find(result, codec) == result.end()) {
                result.push_back(codec);
            }
        }
    }
    if (fallbackId != AV_CODEC_ID_NONE) {
        if (const AVCodec* codec = avcodec_find_encoder(fallbackId)) {
            if ((allowGpl || !isGplEncoder(codec->name)) &&
                std::ranges::find(result, codec) == result.end()) {
                result.push_back(codec);
            }
        }
    }
    return result;
}

const AVCodec* FFmpegFrameEncoder::findEncoderForFormat(FrameFormat format)
{
    auto list = findEncoderCandidates(format, HwAccelMode::SoftwareOnly);
    return list.empty() ? nullptr : list.front();
}

bool FFmpegFrameEncoder::supportFormat(FrameFormat format)
{
    return findEncoderForFormat(format) != nullptr;
}

FFmpegFrameEncoder::FFmpegFrameEncoder(FrameFormat format)
    : m_format(format)
    , m_hwMode(detectHwAccelModeFromEnv())
{
    if (ffmpegBuildHasGpl() && !gplEncodersAllowed()) {
        ELOG_WARN("Linked FFmpeg was built with --enable-gpl; GPL software encoders "
                  "(libx264/libx265) are disabled by default. Set "
                  "FRAMEDAG_ALLOW_GPL_ENCODERS=1 only if GPL distribution obligations "
                  "are accepted, or link an LGPL-only FFmpeg (see THIRD_PARTY_NOTICES.md).");
    }
}

FFmpegFrameEncoder::~FFmpegFrameEncoder()
{
    std::scoped_lock lock(m_mutex);
    for (auto& [id, stream] : m_streams) {
        (void)id;
        stream->dest.store(nullptr, std::memory_order_release);
    }
    m_streams.clear();
}

void FFmpegFrameEncoder::setHwAccelMode(HwAccelMode mode)
{
    m_hwMode.store(mode, std::memory_order_release);
}

std::string FFmpegFrameEncoder::activeEncoderName(int32_t streamId)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_streams.find(streamId);
    return it == m_streams.end() ? "" : it->second->encoderName;
}

bool FFmpegFrameEncoder::canSimulcast(FrameFormat format, uint32_t width, uint32_t height)
{
    return format == m_format && width > 0 && height > 0 && supportFormat(format);
}

bool FFmpegFrameEncoder::isIdle()
{
    std::scoped_lock lock(m_mutex);
    return m_streams.empty();
}

int32_t FFmpegFrameEncoder::generateStream(uint32_t width,
                                           uint32_t height,
                                           uint32_t frameRate,
                                           uint32_t bitrateKbps,
                                           uint32_t keyFrameIntervalSeconds,
                                           FrameDestination* dest)
{
    if (width == 0 || height == 0 || !dest) {
        return -1;
    }

    const HwAccelMode mode = m_hwMode.load(std::memory_order_acquire);
    const auto candidates = findEncoderCandidates(m_format, mode);
    if (candidates.empty()) {
        ELOG_ERROR_T("No FFmpeg encoder found for format %s", getFormatStr(m_format));
        return -1;
    }

    auto stream = std::make_shared<EncoderStream>();
    stream->width = width;
    stream->height = height;
    stream->frameRate = std::max(1u, frameRate);
    stream->bitrateKbps.store(std::max(10u, bitrateKbps), std::memory_order_relaxed);
    stream->keyFrameIntervalSeconds = std::max(1u, keyFrameIntervalSeconds);
    stream->dest.store(dest, std::memory_order_release);

    const AVCodec* openedCodec = nullptr;
    for (const AVCodec* codec : candidates) {
        AVCodecContextPtr ctx(avcodec_alloc_context3(codec));
        if (!ctx) {
            continue;
        }
        ctx->width = static_cast<int>(width);
        ctx->height = static_cast<int>(height);
        ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        ctx->time_base = AVRational{1, static_cast<int>(stream->frameRate)};
        ctx->framerate = AVRational{static_cast<int>(stream->frameRate), 1};
        ctx->bit_rate = static_cast<int64_t>(stream->bitrateKbps.load(std::memory_order_relaxed)) * 1000;
        ctx->gop_size = static_cast<int>(stream->frameRate * stream->keyFrameIntervalSeconds);
        ctx->max_b_frames = 0;
        ctx->thread_count = 1;

        const std::string_view encName(codec->name ? codec->name : "");
        if (encName == "libvpx" || encName == "libvpx-vp9") {
            av_opt_set(ctx->priv_data, "deadline", "realtime", 0);
            av_opt_set_int(ctx->priv_data, "cpu-used", 8, 0);
            av_opt_set_int(ctx->priv_data, "lag-in-frames", 0, 0);
        } else if (encName == "libx264") {
            av_opt_set(ctx->priv_data, "preset", "ultrafast", 0);
            av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
            av_opt_set(ctx->priv_data, "profile", "baseline", 0);
        } else if (encName == "libx265") {
            av_opt_set(ctx->priv_data, "preset", "ultrafast", 0);
            av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
            av_opt_set(ctx->priv_data, "x265-params", "repeat-headers=1:log-level=error", 0);
        } else if (encName == "libaom-av1") {
            av_opt_set(ctx->priv_data, "usage", "realtime", 0);
            av_opt_set_int(ctx->priv_data, "cpu-used", 8, 0);
            av_opt_set_int(ctx->priv_data, "lag-in-frames", 0, 0);
            av_opt_set_int(ctx->priv_data, "error-resilient", 1, 0);
        } else if (encName == "libsvtav1") {
            av_opt_set_int(ctx->priv_data, "preset", 12, 0);
            av_opt_set(ctx->priv_data, "svtav1-params", "pred-struct=1:lookahead=0", 0);
        }

        const int ret = avcodec_open2(ctx.get(), codec, nullptr);
        if (ret == 0) {
            stream->ctx = std::move(ctx);
            stream->encoderName = codec->name ? codec->name : "";
            openedCodec = codec;
            break;
        }
        ELOG_DEBUG_T("Encoder candidate %s unavailable (%s), trying next fallback",
                     codec->name ? codec->name : "unknown", ffmpegErrorString(ret).c_str());
    }

    if (!openedCodec || !stream->ctx) {
        ELOG_ERROR_T("All FFmpeg encoder candidates failed for format %s", getFormatStr(m_format));
        return -1;
    }

    stream->avFrame.reset(av_frame_alloc());
    if (!stream->avFrame) {
        return -1;
    }
    stream->avFrame->format = AV_PIX_FMT_YUV420P;
    stream->avFrame->width = static_cast<int>(width);
    stream->avFrame->height = static_cast<int>(height);
    if (av_frame_get_buffer(stream->avFrame.get(), 32) < 0) {
        return -1;
    }

    stream->pkt.reset(av_packet_alloc());
    if (!stream->pkt) {
        return -1;
    }

    std::scoped_lock lock(m_mutex);
    const int32_t id = m_nextStreamId++;
    stream->id = id;
    m_streams.emplace(id, std::move(stream));
    ELOG_DEBUG_T("Generated %s stream id=%d (%ux%u @ %ufps, %ukbps, encoder=%s)",
                 getFormatStr(m_format), id, width, height, frameRate, bitrateKbps,
                 openedCodec->name ? openedCodec->name : "unknown");
    return id;
}

void FFmpegFrameEncoder::degenerateStream(int32_t streamId)
{
    std::shared_ptr<EncoderStream> removed;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_streams.find(streamId);
        if (it != m_streams.end()) {
            it->second->dest.store(nullptr, std::memory_order_release);
            removed = std::move(it->second);
            m_streams.erase(it);
        }
    }
    (void)removed;
}

void FFmpegFrameEncoder::setBitrate(unsigned short kbps, int32_t streamId)
{
    std::shared_ptr<EncoderStream> stream;
    {
        std::scoped_lock lock(m_mutex);
        if (auto it = m_streams.find(streamId); it != m_streams.end()) {
            stream = it->second;
        }
    }
    if (stream) {
        const uint32_t target = std::max<uint32_t>(10u, kbps);
        stream->bitrateKbps.store(target, std::memory_order_relaxed);
        stream->pendingBitrateKbps.store(target, std::memory_order_release);
    }
}

void FFmpegFrameEncoder::requestKeyFrame(int32_t streamId)
{
    std::shared_ptr<EncoderStream> stream;
    {
        std::scoped_lock lock(m_mutex);
        if (auto it = m_streams.find(streamId); it != m_streams.end()) {
            stream = it->second;
        }
    }
    if (stream) {
        stream->forceKeyFrame.store(true, std::memory_order_release);
    }
}

void FFmpegFrameEncoder::onFrame(const Frame& frame)
{
    if (frame.format != FRAME_FORMAT_I420 || !frame.payload) {
        return;
    }

    const auto* rawFrame = reinterpret_cast<const RawVideoFrame*>(frame.payload);
    if (!rawFrame || !rawFrame->buffer) {
        return;
    }

    std::vector<std::shared_ptr<EncoderStream>> snapshot;
    {
        std::scoped_lock lock(m_mutex);
        snapshot.reserve(m_streams.size());
        for (const auto& [id, stream] : m_streams) {
            (void)id;
            snapshot.push_back(stream);
        }
    }

    const uint32_t ts = rawFrame->timestamp ? rawFrame->timestamp : frame.timeStamp;
    for (auto& stream : snapshot) {
        encodeStream(*stream, rawFrame->buffer.get(), ts);
    }
}

void FFmpegFrameEncoder::encodeStream(EncoderStream& stream, const I420Buffer* src, uint32_t timestamp)
{
    std::vector<EncodedPacketCopy> packets;
    {
        std::scoped_lock lock(stream.encodeMutex);
        if (!stream.ctx || !stream.avFrame || !stream.pkt || !stream.dest.load(std::memory_order_acquire)) {
            return;
        }

        if (const uint32_t newBitrate = stream.pendingBitrateKbps.exchange(0u, std::memory_order_acq_rel);
            newBitrate > 0u) {
            stream.ctx->bit_rate = static_cast<int64_t>(newBitrate) * 1000;
        }

        const I420Buffer* input = src;
        if (static_cast<uint32_t>(src->width()) != stream.width ||
            static_cast<uint32_t>(src->height()) != stream.height) {
            if (!stream.scaledBuffer ||
                static_cast<uint32_t>(stream.scaledBuffer->width()) != stream.width ||
                static_cast<uint32_t>(stream.scaledBuffer->height()) != stream.height) {
                stream.scaledBuffer = I420Buffer::Create(
                    static_cast<int>(stream.width), static_cast<int>(stream.height));
            }
            if (!stream.scaledBuffer || !m_converter.convert(src, stream.scaledBuffer.get())) {
                ELOG_ERROR_T("Failed to scale input frame for stream id=%d", stream.id);
                return;
            }
            input = stream.scaledBuffer.get();
        }

        if (av_frame_make_writable(stream.avFrame.get()) < 0) {
            return;
        }

        const int w = static_cast<int>(stream.width);
        const int h = static_cast<int>(stream.height);
        const int cw = (w + 1) / 2;
        const int ch = (h + 1) / 2;

        for (int y = 0; y < h; ++y) {
            std::memcpy(stream.avFrame->data[0] + y * stream.avFrame->linesize[0],
                        input->DataY() + y * input->StrideY(),
                        static_cast<size_t>(w));
        }
        for (int y = 0; y < ch; ++y) {
            std::memcpy(stream.avFrame->data[1] + y * stream.avFrame->linesize[1],
                        input->DataU() + y * input->StrideU(),
                        static_cast<size_t>(cw));
            std::memcpy(stream.avFrame->data[2] + y * stream.avFrame->linesize[2],
                        input->DataV() + y * input->StrideV(),
                        static_cast<size_t>(cw));
        }

        stream.avFrame->pts = stream.frameIndex++;
        if (stream.forceKeyFrame.exchange(false, std::memory_order_acq_rel)) {
            stream.avFrame->pict_type = AV_PICTURE_TYPE_I;
            stream.avFrame->key_frame = 1;
        } else {
            stream.avFrame->pict_type = AV_PICTURE_TYPE_NONE;
            stream.avFrame->key_frame = 0;
        }

        int ret = avcodec_send_frame(stream.ctx.get(), stream.avFrame.get());
        if (ret < 0) {
            ELOG_ERROR_T("avcodec_send_frame failed for stream id=%d: %s",
                         stream.id, ffmpegErrorString(ret).c_str());
            return;
        }

        while (true) {
            ret = avcodec_receive_packet(stream.ctx.get(), stream.pkt.get());
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                break;
            }
            if (ret < 0) {
                ELOG_ERROR_T("avcodec_receive_packet failed for stream id=%d: %s",
                             stream.id, ffmpegErrorString(ret).c_str());
                break;
            }
            if (stream.pkt->size > 0) {
                packets.push_back(EncodedPacketCopy{
                    .data = std::vector<uint8_t>(
                        stream.pkt->data, stream.pkt->data + stream.pkt->size),
                    .timestamp = timestamp,
                    .width = static_cast<uint16_t>(stream.width),
                    .height = static_cast<uint16_t>(stream.height),
                    .isKeyFrame = ((stream.pkt->flags & AV_PKT_FLAG_KEY) != 0),
                });
            }
            av_packet_unref(stream.pkt.get());
        }
    }

    // Deliver outside both m_mutex and encodeMutex so callbacks may safely call
    // requestKeyFrame(), setBitrate(), or degenerateStream() without deadlocking.
    for (auto& pktCopy : packets) {
        FrameDestination* target = stream.dest.load(std::memory_order_acquire);
        if (!target) {
            break;
        }
        Frame outFrame{};
        outFrame.format = m_format;
        outFrame.payload = pktCopy.data.data();
        outFrame.length = static_cast<uint32_t>(pktCopy.data.size());
        outFrame.timeStamp = pktCopy.timestamp;
        outFrame.additionalInfo.video.width = pktCopy.width;
        outFrame.additionalInfo.video.height = pktCopy.height;
        outFrame.additionalInfo.video.isKeyFrame = pktCopy.isKeyFrame;
        target->onFrame(outFrame);
    }
}

} // namespace framedag_base

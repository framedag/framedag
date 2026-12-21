// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "FFmpegFrameEncoder.h"

#include <algorithm>
#include <cstring>
#include <vector>

extern "C" {
#include <libavutil/opt.h>
}

namespace owt_base {

DEFINE_LOGGER(FFmpegFrameEncoder, "owt.FFmpegFrameEncoder");

FFmpegFrameEncoder::EncoderStream::~EncoderStream()
{
    if (pkt) {
        av_packet_free(&pkt);
    }
    if (avFrame) {
        av_frame_free(&avFrame);
    }
    if (ctx) {
        avcodec_free_context(&ctx);
    }
}

const AVCodec* FFmpegFrameEncoder::findEncoderForFormat(FrameFormat format)
{
    std::vector<const char*> candidates;
    AVCodecID fallbackId = AV_CODEC_ID_NONE;

    switch (format) {
        case FRAME_FORMAT_VP8:
            candidates = {"libvpx"};
            fallbackId = AV_CODEC_ID_VP8;
            break;
        case FRAME_FORMAT_VP9:
            candidates = {"libvpx-vp9"};
            fallbackId = AV_CODEC_ID_VP9;
            break;
        case FRAME_FORMAT_H264:
            candidates = {"libx264", "libopenh264"};
            fallbackId = AV_CODEC_ID_H264;
            break;
        case FRAME_FORMAT_H265:
            candidates = {"libx265"};
            fallbackId = AV_CODEC_ID_HEVC;
            break;
        case FRAME_FORMAT_AV1:
            candidates = {"libsvtav1", "libaom-av1"};
            fallbackId = AV_CODEC_ID_AV1;
            break;
        default:
            return nullptr;
    }

    for (const char* name : candidates) {
        if (const AVCodec* codec = avcodec_find_encoder_by_name(name)) {
            return codec;
        }
    }
    if (fallbackId != AV_CODEC_ID_NONE) {
        return avcodec_find_encoder(fallbackId);
    }
    return nullptr;
}

bool FFmpegFrameEncoder::supportFormat(FrameFormat format)
{
    return findEncoderForFormat(format) != nullptr;
}

FFmpegFrameEncoder::FFmpegFrameEncoder(FrameFormat format)
    : m_format(format)
{
}

FFmpegFrameEncoder::~FFmpegFrameEncoder()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_streams.clear();
}

bool FFmpegFrameEncoder::canSimulcast(FrameFormat format, uint32_t width, uint32_t height)
{
    return format == m_format && width > 0 && height > 0 && supportFormat(format);
}

bool FFmpegFrameEncoder::isIdle()
{
    std::lock_guard<std::mutex> lock(m_mutex);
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

    const AVCodec* codec = findEncoderForFormat(m_format);
    if (!codec) {
        ELOG_ERROR_T("No FFmpeg encoder found for format %s", getFormatStr(m_format));
        return -1;
    }

    auto stream = std::make_unique<EncoderStream>();
    stream->width = width;
    stream->height = height;
    stream->frameRate = std::max(1u, frameRate);
    stream->bitrateKbps = std::max(10u, bitrateKbps);
    stream->keyFrameIntervalSeconds = std::max(1u, keyFrameIntervalSeconds);
    stream->dest = dest;

    stream->ctx = avcodec_alloc_context3(codec);
    if (!stream->ctx) {
        ELOG_ERROR_T("Failed to allocate AVCodecContext for %s", codec->name);
        return -1;
    }

    stream->ctx->width = static_cast<int>(width);
    stream->ctx->height = static_cast<int>(height);
    stream->ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    stream->ctx->time_base = AVRational{1, static_cast<int>(stream->frameRate)};
    stream->ctx->framerate = AVRational{static_cast<int>(stream->frameRate), 1};
    stream->ctx->bit_rate = static_cast<int64_t>(stream->bitrateKbps) * 1000;
    stream->ctx->gop_size = static_cast<int>(stream->frameRate * stream->keyFrameIntervalSeconds);
    stream->ctx->max_b_frames = 0;
    stream->ctx->thread_count = 1;

    if (m_format == FRAME_FORMAT_VP8 || m_format == FRAME_FORMAT_VP9) {
        av_opt_set(stream->ctx->priv_data, "deadline", "realtime", 0);
        av_opt_set_int(stream->ctx->priv_data, "cpu-used", 8, 0);
        av_opt_set_int(stream->ctx->priv_data, "lag-in-frames", 0, 0);
    } else if (m_format == FRAME_FORMAT_H264) {
        av_opt_set(stream->ctx->priv_data, "preset", "ultrafast", 0);
        av_opt_set(stream->ctx->priv_data, "tune", "zerolatency", 0);
        av_opt_set(stream->ctx->priv_data, "profile", "baseline", 0);
    } else if (m_format == FRAME_FORMAT_H265) {
        av_opt_set(stream->ctx->priv_data, "preset", "ultrafast", 0);
        av_opt_set(stream->ctx->priv_data, "tune", "zerolatency", 0);
    }

    int ret = avcodec_open2(stream->ctx, codec, nullptr);
    if (ret < 0) {
        char errbuf[256] = {};
        av_strerror(ret, errbuf, sizeof(errbuf));
        ELOG_ERROR_T("Failed to open encoder %s: %s", codec->name, errbuf);
        return -1;
    }

    stream->avFrame = av_frame_alloc();
    if (!stream->avFrame) {
        return -1;
    }
    stream->avFrame->format = AV_PIX_FMT_YUV420P;
    stream->avFrame->width = static_cast<int>(width);
    stream->avFrame->height = static_cast<int>(height);
    ret = av_frame_get_buffer(stream->avFrame, 32);
    if (ret < 0) {
        return -1;
    }

    stream->pkt = av_packet_alloc();
    if (!stream->pkt) {
        return -1;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    const int32_t id = m_nextStreamId++;
    stream->id = id;
    m_streams.emplace(id, std::move(stream));
    ELOG_DEBUG_T("Generated %s stream id=%d (%ux%u @ %ufps, %ukbps, encoder=%s)",
                 getFormatStr(m_format), id, width, height, frameRate, bitrateKbps, codec->name);
    return id;
}

void FFmpegFrameEncoder::degenerateStream(int32_t streamId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_streams.erase(streamId);
}

void FFmpegFrameEncoder::setBitrate(unsigned short kbps, int32_t streamId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_streams.find(streamId);
    if (it != m_streams.end() && it->second->ctx) {
        it->second->bitrateKbps = std::max<uint32_t>(10, kbps);
        it->second->ctx->bit_rate = static_cast<int64_t>(it->second->bitrateKbps) * 1000;
    }
}

void FFmpegFrameEncoder::requestKeyFrame(int32_t streamId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_streams.find(streamId);
    if (it != m_streams.end()) {
        it->second->forceKeyFrame.store(true, std::memory_order_release);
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

    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& [id, stream] : m_streams) {
        encodeStream(*stream, rawFrame->buffer.get(), rawFrame->timestamp ? rawFrame->timestamp : frame.timeStamp);
    }
}

void FFmpegFrameEncoder::encodeStream(EncoderStream& stream, const I420Buffer* src, uint32_t timestamp)
{
    const I420Buffer* input = src;
    if (static_cast<uint32_t>(src->width()) != stream.width ||
        static_cast<uint32_t>(src->height()) != stream.height) {
        if (!stream.scaledBuffer ||
            static_cast<uint32_t>(stream.scaledBuffer->width()) != stream.width ||
            static_cast<uint32_t>(stream.scaledBuffer->height()) != stream.height) {
            stream.scaledBuffer = I420Buffer::Create(static_cast<int>(stream.width), static_cast<int>(stream.height));
        }
        if (!stream.scaledBuffer || !m_converter.convert(src, stream.scaledBuffer.get())) {
            ELOG_ERROR_T("Failed to scale input frame for stream id=%d", stream.id);
            return;
        }
        input = stream.scaledBuffer.get();
    }

    if (av_frame_make_writable(stream.avFrame) < 0) {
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
        stream.avFrame->flags |= AV_FRAME_FLAG_KEY;
    } else {
        stream.avFrame->pict_type = AV_PICTURE_TYPE_NONE;
        stream.avFrame->flags &= ~AV_FRAME_FLAG_KEY;
    }

    int ret = avcodec_send_frame(stream.ctx, stream.avFrame);
    if (ret < 0) {
        char errbuf[256] = {};
        av_strerror(ret, errbuf, sizeof(errbuf));
        ELOG_ERROR_T("avcodec_send_frame failed for stream id=%d: %s", stream.id, errbuf);
        return;
    }

    while (true) {
        ret = avcodec_receive_packet(stream.ctx, stream.pkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            char errbuf[256] = {};
            av_strerror(ret, errbuf, sizeof(errbuf));
            ELOG_ERROR_T("avcodec_receive_packet failed for stream id=%d: %s", stream.id, errbuf);
            break;
        }

        if (stream.dest && stream.pkt->size > 0) {
            Frame outFrame{};
            outFrame.format = m_format;
            outFrame.payload = stream.pkt->data;
            outFrame.length = static_cast<uint32_t>(stream.pkt->size);
            outFrame.timeStamp = timestamp;
            outFrame.additionalInfo.video.width = static_cast<uint16_t>(stream.width);
            outFrame.additionalInfo.video.height = static_cast<uint16_t>(stream.height);
            outFrame.additionalInfo.video.isKeyFrame = ((stream.pkt->flags & AV_PKT_FLAG_KEY) != 0);
            stream.dest->onFrame(outFrame);
        }
        av_packet_unref(stream.pkt);
    }
}

} // namespace owt_base

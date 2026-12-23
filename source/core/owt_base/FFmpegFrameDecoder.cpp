// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "FFmpegFrameDecoder.h"

#include <cstring>
#include <vector>

#include <libyuv/convert.h>
#include <libyuv/planar_functions.h>

namespace owt_base {

DEFINE_LOGGER(FFmpegFrameDecoder, "owt.FFmpegFrameDecoder");

namespace {

[[nodiscard]] constexpr AVCodecID toAVCodecId(FrameFormat format) noexcept
{
    switch (format) {
        case FRAME_FORMAT_H264: return AV_CODEC_ID_H264;
        case FRAME_FORMAT_H265: return AV_CODEC_ID_HEVC;
        case FRAME_FORMAT_VP8:  return AV_CODEC_ID_VP8;
        case FRAME_FORMAT_VP9:  return AV_CODEC_ID_VP9;
        case FRAME_FORMAT_AV1:  return AV_CODEC_ID_AV1;
        default:                return AV_CODEC_ID_NONE;
    }
}

struct DecodedOutput {
    std::shared_ptr<I420Buffer> buffer;
    uint32_t timestamp = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    bool isKeyFrame = false;
};

} // namespace

bool FFmpegFrameDecoder::supportFormat(FrameFormat format)
{
    const AVCodecID id = toAVCodecId(format);
    return id != AV_CODEC_ID_NONE && avcodec_find_decoder(id) != nullptr;
}

void FFmpegFrameDecoder::resetLocked()
{
    m_swsCtx.reset();
    m_packet.reset();
    m_decFrame.reset();
    m_decCtx.reset();
    m_bufferManager.reset();
    m_swsSrcWidth = 0;
    m_swsSrcHeight = 0;
    m_swsSrcFmt = AV_PIX_FMT_NONE;
}

bool FFmpegFrameDecoder::init(FrameFormat format)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    resetLocked();

    const AVCodecID codecId = toAVCodecId(format);
    if (codecId == AV_CODEC_ID_NONE) {
        ELOG_ERROR_T("Unsupported video frame format %s(%d)", getFormatStr(format), format);
        return false;
    }

    const AVCodec* dec = avcodec_find_decoder(codecId);
    if (!dec) {
        ELOG_ERROR_T("Could not find ffmpeg decoder %s", avcodec_get_name(codecId));
        return false;
    }

    AVCodecContextPtr decCtx(avcodec_alloc_context3(dec));
    if (!decCtx) {
        ELOG_ERROR_T("Could not alloc ffmpeg decoder context");
        return false;
    }

    decCtx->thread_count = 1;
    const int ret = avcodec_open2(decCtx.get(), dec, nullptr);
    if (ret < 0) {
        ELOG_ERROR_T("Could not open ffmpeg decoder context, %s", ffmpegErrorString(ret).c_str());
        return false;
    }

    AVFramePtr decFrame(av_frame_alloc());
    AVPacketPtr packet(av_packet_alloc());
    if (!decFrame || !packet) {
        ELOG_ERROR_T("Could not allocate AVFrame/AVPacket");
        return false;
    }

    m_decCtx = std::move(decCtx);
    m_decFrame = std::move(decFrame);
    m_packet = std::move(packet);
    m_bufferManager = std::make_unique<I420BufferManager>(50);
    ELOG_DEBUG_T("Created %s decoder (%s).", getFormatStr(format), dec->name);
    return true;
}

void FFmpegFrameDecoder::onFrame(const Frame& frame)
{
    if (!frame.payload || frame.length == 0) {
        return;
    }

    std::vector<DecodedOutput> outputs;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_decCtx || !m_decFrame || !m_packet || !m_bufferManager) {
            return;
        }

        av_packet_unref(m_packet.get());
        int ret = av_new_packet(m_packet.get(), static_cast<int>(frame.length));
        if (ret < 0) {
            ELOG_ERROR_T("Failed to allocate packet payload, %s", ffmpegErrorString(ret).c_str());
            return;
        }
        std::memcpy(m_packet->data, frame.payload, frame.length);
        m_packet->pts = static_cast<int64_t>(frame.timeStamp);
        m_packet->dts = static_cast<int64_t>(frame.timeStamp);

        ret = avcodec_send_packet(m_decCtx.get(), m_packet.get());
        av_packet_unref(m_packet.get());
        if (ret < 0) {
            ELOG_ERROR_T("Error while send packet, %s", ffmpegErrorString(ret).c_str());
            return;
        }

        while (true) {
            ret = avcodec_receive_frame(m_decCtx.get(), m_decFrame.get());
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                break;
            }
            if (ret < 0) {
                ELOG_ERROR_T("Error while receive frame, %s", ffmpegErrorString(ret).c_str());
                break;
            }

            const int width = m_decFrame->width;
            const int height = m_decFrame->height;
            auto i420 = m_bufferManager->getFreeBuffer(
                static_cast<uint32_t>(width), static_cast<uint32_t>(height));
            if (!i420) {
                ELOG_ERROR_T("No free I420 buffer for %dx%d", width, height);
                av_frame_unref(m_decFrame.get());
                continue;
            }

            const auto pixFmt = static_cast<AVPixelFormat>(m_decFrame->format);
            if (pixFmt == AV_PIX_FMT_YUV420P || pixFmt == AV_PIX_FMT_YUVJ420P) {
                libyuv::I420Copy(
                    m_decFrame->data[0], m_decFrame->linesize[0],
                    m_decFrame->data[1], m_decFrame->linesize[1],
                    m_decFrame->data[2], m_decFrame->linesize[2],
                    i420->MutableDataY(), i420->StrideY(),
                    i420->MutableDataU(), i420->StrideU(),
                    i420->MutableDataV(), i420->StrideV(),
                    width, height);
            } else {
                if (!m_swsCtx || m_swsSrcWidth != width || m_swsSrcHeight != height || m_swsSrcFmt != pixFmt) {
                    m_swsCtx.reset(sws_getContext(
                        width, height, pixFmt,
                        width, height, AV_PIX_FMT_YUV420P,
                        SWS_BILINEAR, nullptr, nullptr, nullptr));
                    m_swsSrcWidth = width;
                    m_swsSrcHeight = height;
                    m_swsSrcFmt = pixFmt;
                }
                if (!m_swsCtx) {
                    ELOG_ERROR_T("Failed to create SwsContext for pix_fmt=%d", static_cast<int>(pixFmt));
                    av_frame_unref(m_decFrame.get());
                    continue;
                }
                uint8_t* dstData[3] = {
                    i420->MutableDataY(),
                    i420->MutableDataU(),
                    i420->MutableDataV()
                };
                int dstStride[3] = {
                    i420->StrideY(),
                    i420->StrideU(),
                    i420->StrideV()
                };
                sws_scale(m_swsCtx.get(), m_decFrame->data, m_decFrame->linesize,
                          0, height, dstData, dstStride);
            }

            outputs.push_back(DecodedOutput{
                .buffer = std::move(i420),
                .timestamp = static_cast<uint32_t>(
                    m_decFrame->pts != AV_NOPTS_VALUE ? m_decFrame->pts : frame.timeStamp),
                .width = static_cast<uint16_t>(width),
                .height = static_cast<uint16_t>(height),
                .isKeyFrame = (m_decFrame->key_frame != 0 ||
                               m_decFrame->pict_type == AV_PICTURE_TYPE_I),
            });
            av_frame_unref(m_decFrame.get());
        }
    }

    // Deliver outside m_mutex so downstream callbacks cannot deadlock on re-entrant calls.
    for (auto& out : outputs) {
        RawVideoFrame rawFrame;
        rawFrame.buffer = std::move(out.buffer);
        rawFrame.timestamp = out.timestamp;

        Frame outFrame{};
        outFrame.format = FRAME_FORMAT_I420;
        outFrame.payload = reinterpret_cast<uint8_t*>(&rawFrame);
        outFrame.length = 0;
        outFrame.timeStamp = rawFrame.timestamp;
        outFrame.additionalInfo.video.width = out.width;
        outFrame.additionalInfo.video.height = out.height;
        outFrame.additionalInfo.video.isKeyFrame = out.isKeyFrame;
        deliverFrame(outFrame);
    }
}

} // namespace owt_base

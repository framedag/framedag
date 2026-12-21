// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "FFmpegFrameDecoder.h"

#include <cstring>

#include <libyuv/convert.h>
#include <libyuv/planar_functions.h>

namespace owt_base {

DEFINE_LOGGER(FFmpegFrameDecoder, "owt.FFmpegFrameDecoder");

namespace {

AVCodecID toAVCodecId(FrameFormat format)
{
    switch (format) {
        case FRAME_FORMAT_H264:
            return AV_CODEC_ID_H264;
        case FRAME_FORMAT_H265:
            return AV_CODEC_ID_HEVC;
        case FRAME_FORMAT_VP8:
            return AV_CODEC_ID_VP8;
        case FRAME_FORMAT_VP9:
            return AV_CODEC_ID_VP9;
        case FRAME_FORMAT_AV1:
            return AV_CODEC_ID_AV1;
        default:
            return AV_CODEC_ID_NONE;
    }
}

} // namespace

bool FFmpegFrameDecoder::supportFormat(FrameFormat format)
{
    const AVCodecID id = toAVCodecId(format);
    return id != AV_CODEC_ID_NONE && avcodec_find_decoder(id) != nullptr;
}

FFmpegFrameDecoder::FFmpegFrameDecoder() = default;

FFmpegFrameDecoder::~FFmpegFrameDecoder()
{
    if (m_swsCtx) {
        sws_freeContext(m_swsCtx);
        m_swsCtx = nullptr;
    }
    if (m_packet) {
        av_packet_free(&m_packet);
    }
    if (m_decFrame) {
        av_frame_free(&m_decFrame);
    }
    if (m_decCtx) {
        avcodec_free_context(&m_decCtx);
    }
}

bool FFmpegFrameDecoder::init(FrameFormat format)
{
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

    m_decCtx = avcodec_alloc_context3(dec);
    if (!m_decCtx) {
        ELOG_ERROR_T("Could not alloc ffmpeg decoder context");
        return false;
    }

    m_decCtx->thread_count = 1;
    int ret = avcodec_open2(m_decCtx, dec, nullptr);
    if (ret < 0) {
        ELOG_ERROR_T("Could not open ffmpeg decoder context, %s", ff_err2str(ret));
        avcodec_free_context(&m_decCtx);
        return false;
    }

    m_decFrame = av_frame_alloc();
    if (!m_decFrame) {
        ELOG_ERROR_T("Could not allocate dec frame");
        avcodec_free_context(&m_decCtx);
        return false;
    }

    m_packet = av_packet_alloc();
    if (!m_packet) {
        ELOG_ERROR_T("Could not allocate AVPacket");
        av_frame_free(&m_decFrame);
        avcodec_free_context(&m_decCtx);
        return false;
    }

    m_bufferManager = std::make_unique<I420BufferManager>(50);
    ELOG_DEBUG_T("Created %s decoder (%s).", getFormatStr(format), dec->name);
    return true;
}

void FFmpegFrameDecoder::onFrame(const Frame& frame)
{
    if (!m_decCtx || !m_decFrame || !m_packet || !frame.payload || frame.length == 0) {
        return;
    }

    av_packet_unref(m_packet);
    int ret = av_new_packet(m_packet, static_cast<int>(frame.length));
    if (ret < 0) {
        ELOG_ERROR_T("Failed to allocate packet payload, %s", ff_err2str(ret));
        return;
    }
    std::memcpy(m_packet->data, frame.payload, frame.length);
    m_packet->pts = static_cast<int64_t>(frame.timeStamp);
    m_packet->dts = static_cast<int64_t>(frame.timeStamp);

    ret = avcodec_send_packet(m_decCtx, m_packet);
    av_packet_unref(m_packet);
    if (ret < 0) {
        ELOG_ERROR_T("Error while send packet, %s", ff_err2str(ret));
        return;
    }

    while (true) {
        ret = avcodec_receive_frame(m_decCtx, m_decFrame);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            ELOG_ERROR_T("Error while receive frame, %s", ff_err2str(ret));
            break;
        }

        const int width = m_decFrame->width;
        const int height = m_decFrame->height;
        auto i420 = m_bufferManager->getFreeBuffer(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
        if (!i420) {
            ELOG_ERROR_T("No free I420 buffer for %dx%d", width, height);
            av_frame_unref(m_decFrame);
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
                if (m_swsCtx) {
                    sws_freeContext(m_swsCtx);
                }
                m_swsCtx = sws_getContext(
                    width, height, pixFmt,
                    width, height, AV_PIX_FMT_YUV420P,
                    SWS_BILINEAR, nullptr, nullptr, nullptr);
                m_swsSrcWidth = width;
                m_swsSrcHeight = height;
                m_swsSrcFmt = pixFmt;
            }
            if (!m_swsCtx) {
                ELOG_ERROR_T("Failed to create SwsContext for pix_fmt=%d", static_cast<int>(pixFmt));
                av_frame_unref(m_decFrame);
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
            sws_scale(m_swsCtx, m_decFrame->data, m_decFrame->linesize, 0, height, dstData, dstStride);
        }

        RawVideoFrame rawFrame;
        rawFrame.buffer = i420;
        rawFrame.timestamp = static_cast<uint32_t>(
            m_decFrame->pts != AV_NOPTS_VALUE ? m_decFrame->pts : frame.timeStamp);

        Frame outFrame{};
        outFrame.format = FRAME_FORMAT_I420;
        outFrame.payload = reinterpret_cast<uint8_t*>(&rawFrame);
        outFrame.length = 0;
        outFrame.timeStamp = rawFrame.timestamp;
        outFrame.additionalInfo.video.width = static_cast<uint16_t>(width);
        outFrame.additionalInfo.video.height = static_cast<uint16_t>(height);
        outFrame.additionalInfo.video.isKeyFrame = ((m_decFrame->flags & AV_FRAME_FLAG_KEY) != 0);

        av_frame_unref(m_decFrame);
        deliverFrame(outFrame);
    }
}

char* FFmpegFrameDecoder::ff_err2str(int errRet)
{
    av_strerror(errRet, m_errbuff, sizeof(m_errbuff));
    return m_errbuff;
}

} // namespace owt_base

// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "StreamingDemuxer.h"

#include <chrono>
#include <vector>

extern "C" {
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
}

namespace owt_streaming {

DEFINE_LOGGER(StreamingDemuxer, "owt.StreamingDemuxer");

namespace {

owt_base::FrameFormat fromCodecId(AVCodecID id, bool isVideo, std::string& nameOut)
{
    if (isVideo) {
        switch (id) {
            case AV_CODEC_ID_VP8: nameOut = "vp8"; return owt_base::FRAME_FORMAT_VP8;
            case AV_CODEC_ID_VP9: nameOut = "vp9"; return owt_base::FRAME_FORMAT_VP9;
            case AV_CODEC_ID_H264: nameOut = "h264"; return owt_base::FRAME_FORMAT_H264;
            case AV_CODEC_ID_HEVC: nameOut = "h265"; return owt_base::FRAME_FORMAT_H265;
            case AV_CODEC_ID_AV1: nameOut = "av1"; return owt_base::FRAME_FORMAT_AV1;
            default: nameOut.clear(); return owt_base::FRAME_FORMAT_UNKNOWN;
        }
    }
    switch (id) {
        case AV_CODEC_ID_OPUS: nameOut = "opus"; return owt_base::FRAME_FORMAT_OPUS;
        case AV_CODEC_ID_PCM_MULAW: nameOut = "pcmu"; return owt_base::FRAME_FORMAT_PCMU;
        case AV_CODEC_ID_PCM_ALAW: nameOut = "pcma"; return owt_base::FRAME_FORMAT_PCMA;
        default: nameOut.clear(); return owt_base::FRAME_FORMAT_UNKNOWN;
    }
}

} // namespace

StreamingDemuxer::StreamingDemuxer(Config config)
    : m_config(std::move(config))
{
}

StreamingDemuxer::~StreamingDemuxer()
{
    stop();
}

bool StreamingDemuxer::start()
{
    if (m_running.load(std::memory_order_acquire)) {
        return true;
    }
    if (m_config.url.empty()) {
        return false;
    }

    AVDictionary* opts = nullptr;
    if (m_config.url.rfind("rtsp://", 0) == 0 && !m_config.transportProtocol.empty()) {
        av_dict_set(&opts, "rtsp_transport", m_config.transportProtocol.c_str(), 0);
    }

    int ret = avformat_open_input(&m_fmtCtx, m_config.url.c_str(), nullptr, &opts);
    av_dict_free(&opts);
    if (ret < 0 || !m_fmtCtx) {
        char errbuf[256] = {};
        av_strerror(ret, errbuf, sizeof(errbuf));
        ELOG_ERROR("Failed to open input %s: %s", m_config.url.c_str(), errbuf);
        cleanup();
        return false;
    }

    ret = avformat_find_stream_info(m_fmtCtx, nullptr);
    if (ret < 0) {
        char errbuf[256] = {};
        av_strerror(ret, errbuf, sizeof(errbuf));
        ELOG_ERROR("avformat_find_stream_info failed for %s: %s", m_config.url.c_str(), errbuf);
        cleanup();
        return false;
    }

    if (m_config.enableVideo) {
        const int idx = av_find_best_stream(m_fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (idx >= 0) {
            auto* cp = m_fmtCtx->streams[idx]->codecpar;
            const auto fmt = fromCodecId(cp->codec_id, true, m_videoCodecName);
            if (fmt != owt_base::FRAME_FORMAT_UNKNOWN) {
                m_videoStreamIdx = idx;
                m_videoFormat = fmt;
                m_width = cp->width;
                m_height = cp->height;

                // Convert AVCC/HVCC streams into Annex-B for OWT internal pipeline.
                m_videoExtradata.clear();
                if (cp->extradata_size > 0 && cp->extradata &&
                    (fmt == owt_base::FRAME_FORMAT_H264 || fmt == owt_base::FRAME_FORMAT_H265)) {
                    if (cp->extradata[0] == 1) {
                        const char* bsfName =
                            (fmt == owt_base::FRAME_FORMAT_H264) ? "h264_mp4toannexb" : "hevc_mp4toannexb";
                        if (const AVBitStreamFilter* bsf = av_bsf_get_by_name(bsfName)) {
                            if (av_bsf_alloc(bsf, &m_videoBsf) == 0) {
                                avcodec_parameters_copy(m_videoBsf->par_in, cp);
                                m_videoBsf->time_base_in = m_fmtCtx->streams[idx]->time_base;
                                if (av_bsf_init(m_videoBsf) < 0) {
                                    av_bsf_free(&m_videoBsf);
                                }
                            }
                        }
                    } else {
                        // RTSP/most live sources deliver SPS/PPS (or VPS/SPS/PPS) out-of-band as
                        // Annex-B codecpar extradata. Keep it and inject it into keyframes so
                        // recording / streaming-out / WebRTC H.264 paths remain self-contained.
                        m_videoExtradata.assign(cp->extradata,
                                                cp->extradata + cp->extradata_size);
                    }
                }
            }
        }
    }

    if (m_config.enableAudio) {
        const int idx = av_find_best_stream(m_fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (idx >= 0) {
            auto* cp = m_fmtCtx->streams[idx]->codecpar;
            const auto fmt = fromCodecId(cp->codec_id, false, m_audioCodecName);
            if (fmt != owt_base::FRAME_FORMAT_UNKNOWN) {
                m_audioStreamIdx = idx;
                m_audioFormat = fmt;
                m_sampleRate = cp->sample_rate > 0 ? cp->sample_rate : 48000;
#if LIBAVUTIL_VERSION_MAJOR >= 57
                m_channels = cp->ch_layout.nb_channels > 0 ? cp->ch_layout.nb_channels : 2;
#else
                m_channels = cp->channels > 0 ? cp->channels : 2;
#endif
            }
        }
    }

    if (m_videoStreamIdx < 0 && m_audioStreamIdx < 0) {
        ELOG_ERROR("No supported audio/video streams found in %s", m_config.url.c_str());
        cleanup();
        return false;
    }

    m_packetsRead.store(0, std::memory_order_release);
    m_seenVideoKeyframe = false;
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread([this] { demuxLoop(); });
    return true;
}

void StreamingDemuxer::stop()
{
    m_running.store(false, std::memory_order_release);
    if (m_thread.joinable()) {
        m_thread.join();
    }
    cleanup();
}

void StreamingDemuxer::cleanup()
{
    if (m_videoBsf) {
        av_bsf_free(&m_videoBsf);
        m_videoBsf = nullptr;
    }
    m_videoExtradata.clear();
    if (m_fmtCtx) {
        avformat_close_input(&m_fmtCtx);
        m_fmtCtx = nullptr;
    }
    m_videoStreamIdx = -1;
    m_audioStreamIdx = -1;
}

void StreamingDemuxer::demuxLoop()
{
    AVPacket* pkt = av_packet_alloc();
    AVPacket* filtPkt = av_packet_alloc();
    if (!pkt || !filtPkt) {
        av_packet_free(&pkt);
        av_packet_free(&filtPkt);
        m_running.store(false, std::memory_order_release);
        return;
    }

    const bool isLocalFile = (m_config.url.find("://") == std::string::npos);
    while (m_running.load(std::memory_order_acquire)) {
        const int ret = av_read_frame(m_fmtCtx, pkt);
        if (ret < 0) {
            if (ret == AVERROR_EOF) {
                break;
            }
            if (ret == AVERROR(EAGAIN)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            break;
        }

        if (pkt->stream_index == m_videoStreamIdx) {
            AVStream* st = m_fmtCtx->streams[m_videoStreamIdx];
            if ((m_videoFormat == owt_base::FRAME_FORMAT_H264 ||
                 m_videoFormat == owt_base::FRAME_FORMAT_H265) &&
                !m_seenVideoKeyframe) {
                if ((pkt->flags & AV_PKT_FLAG_KEY) == 0) {
                    av_packet_unref(pkt);
                    continue;
                }
                m_seenVideoKeyframe = true;
            }
            if (isLocalFile) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            if (m_videoBsf) {
                if (av_bsf_send_packet(m_videoBsf, pkt) >= 0) {
                    while (av_bsf_receive_packet(m_videoBsf, filtPkt) >= 0) {
                        emitVideoPacket(filtPkt, st);
                        av_packet_unref(filtPkt);
                    }
                }
            } else {
                emitVideoPacket(pkt, st);
            }
        } else if (pkt->stream_index == m_audioStreamIdx) {
            emitAudioPacket(pkt, m_fmtCtx->streams[m_audioStreamIdx]);
        }
        av_packet_unref(pkt);
    }

    av_packet_free(&pkt);
    av_packet_free(&filtPkt);
    m_running.store(false, std::memory_order_release);
}

void StreamingDemuxer::emitVideoPacket(AVPacket* pkt, AVStream* st)
{
    if (!pkt || pkt->size <= 0 || !pkt->data) {
        return;
    }
    std::vector<uint8_t> merged;
    const uint8_t* payload = pkt->data;
    uint32_t payloadSize = static_cast<uint32_t>(pkt->size);
    if (!m_videoExtradata.empty() && (pkt->flags & AV_PKT_FLAG_KEY) != 0) {
        merged.reserve(m_videoExtradata.size() + static_cast<size_t>(pkt->size));
        merged.insert(merged.end(), m_videoExtradata.begin(), m_videoExtradata.end());
        merged.insert(merged.end(), pkt->data, pkt->data + pkt->size);
        payload = merged.data();
        payloadSize = static_cast<uint32_t>(merged.size());
    }
    owt_base::Frame frame{};
    frame.format = m_videoFormat;
    frame.payload = const_cast<uint8_t*>(payload);
    frame.length = payloadSize;
    const int64_t ts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : (pkt->dts != AV_NOPTS_VALUE ? pkt->dts : 0);
    frame.timeStamp = static_cast<uint32_t>(
        av_rescale_q(std::max<int64_t>(0, ts), st->time_base, AVRational{1, 90000}));
    frame.additionalInfo.video.width = static_cast<uint16_t>(m_width);
    frame.additionalInfo.video.height = static_cast<uint16_t>(m_height);
    frame.additionalInfo.video.isKeyFrame = ((pkt->flags & AV_PKT_FLAG_KEY) != 0);
    deliverFrame(frame);
    m_packetsRead.fetch_add(1, std::memory_order_relaxed);
}

void StreamingDemuxer::emitAudioPacket(AVPacket* pkt, AVStream* st)
{
    if (!pkt || pkt->size <= 0 || !pkt->data) {
        return;
    }
    owt_base::Frame frame{};
    frame.format = m_audioFormat;
    frame.payload = pkt->data;
    frame.length = static_cast<uint32_t>(pkt->size);
    const int64_t ts = (pkt->pts != AV_NOPTS_VALUE) ? pkt->pts : (pkt->dts != AV_NOPTS_VALUE ? pkt->dts : 0);
    frame.timeStamp = static_cast<uint32_t>(
        av_rescale_q(std::max<int64_t>(0, ts), st->time_base, AVRational{1, m_sampleRate}));
    frame.additionalInfo.audio.sampleRate = static_cast<uint32_t>(m_sampleRate);
    frame.additionalInfo.audio.channels = static_cast<uint8_t>(m_channels);
    deliverFrame(frame);
    m_packetsRead.fetch_add(1, std::memory_order_relaxed);
}

} // namespace owt_streaming

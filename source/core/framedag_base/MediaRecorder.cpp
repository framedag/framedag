// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "MediaRecorder.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>

#include "FFmpegUtils.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

namespace framedag_base {

DEFINE_LOGGER(MediaRecorder, "framedag.MediaRecorder");

namespace {

bool isVideoFormat(FrameFormat fmt)
{
    return fmt == FRAME_FORMAT_VP8 || fmt == FRAME_FORMAT_VP9 ||
           fmt == FRAME_FORMAT_H264 || fmt == FRAME_FORMAT_H265 ||
           fmt == FRAME_FORMAT_AV1;
}

bool isAudioFormat(FrameFormat fmt)
{
    return fmt == FRAME_FORMAT_OPUS || fmt == FRAME_FORMAT_PCMU || fmt == FRAME_FORMAT_PCMA;
}

AVCodecID toCodecId(FrameFormat fmt)
{
    switch (fmt) {
        case FRAME_FORMAT_VP8: return AV_CODEC_ID_VP8;
        case FRAME_FORMAT_VP9: return AV_CODEC_ID_VP9;
        case FRAME_FORMAT_H264: return AV_CODEC_ID_H264;
        case FRAME_FORMAT_H265: return AV_CODEC_ID_HEVC;
        case FRAME_FORMAT_AV1: return AV_CODEC_ID_AV1;
        case FRAME_FORMAT_OPUS: return AV_CODEC_ID_OPUS;
        case FRAME_FORMAT_PCMU: return AV_CODEC_ID_PCM_MULAW;
        case FRAME_FORMAT_PCMA: return AV_CODEC_ID_PCM_ALAW;
        default: return AV_CODEC_ID_NONE;
    }
}

std::string inferContainerFormat(const std::string& path, const std::string& overrideFmt)
{
    if (!overrideFmt.empty()) {
        return overrideFmt;
    }
    const size_t dot = path.rfind('.');
    if (dot == std::string::npos) {
        return "matroska";
    }
    std::string ext = path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == "mp4" || ext == "m4v") return "mp4";
    if (ext == "webm") return "webm";
    if (ext == "m3u8") return "hls";
    return "matroska";
}

struct NalSpan {
    size_t offset = 0;
    size_t size = 0;
};

bool hasAnnexBStartCode(const uint8_t* data, size_t size)
{
    return (size >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1) ||
           (size >= 3 && data[0] == 0 && data[1] == 0 && data[2] == 1);
}

std::vector<NalSpan> splitAnnexBNals(const uint8_t* data, size_t size)
{
    std::vector<NalSpan> nals;
    size_t i = 0;
    size_t currentStart = 0;
    bool inNal = false;
    while (i + 2 < size) {
        size_t scLen = 0;
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            scLen = 3;
        } else if (i + 3 < size && data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 &&
                   data[i + 3] == 1) {
            scLen = 4;
        }
        if (scLen > 0) {
            if (inNal) {
                size_t end = i;
                while (end > currentStart && data[end - 1] == 0) {
                    --end;
                }
                if (end > currentStart) {
                    nals.push_back({currentStart, end - currentStart});
                }
            }
            i += scLen;
            currentStart = i;
            inNal = true;
            continue;
        }
        ++i;
    }
    if (inNal && currentStart < size) {
        size_t end = size;
        while (end > currentStart && data[end - 1] == 0) {
            --end;
        }
        if (end > currentStart) {
            nals.push_back({currentStart, end - currentStart});
        }
    }
    return nals;
}

std::vector<uint8_t> extractParameterSetsAnnexB(FrameFormat fmt, const std::vector<uint8_t>& data)
{
    if (!hasAnnexBStartCode(data.data(), data.size())) {
        return {};
    }
    const auto nals = splitAnnexBNals(data.data(), data.size());
    std::vector<uint8_t> out;
    for (const auto& nal : nals) {
        if (nal.size == 0) {
            continue;
        }
        bool isParam = false;
        if (fmt == FRAME_FORMAT_H264) {
            const uint8_t t = data[nal.offset] & 0x1F;
            isParam = (t == 7 || t == 8); // SPS, PPS
        } else if (fmt == FRAME_FORMAT_H265) {
            const uint8_t t = (data[nal.offset] >> 1) & 0x3F;
            isParam = (t == 32 || t == 33 || t == 34); // VPS, SPS, PPS
        }
        if (isParam) {
            static constexpr std::array<uint8_t, 4> kStartCode{0, 0, 0, 1};
            out.insert(out.end(), kStartCode.begin(), kStartCode.end());
            out.insert(out.end(), data.begin() + static_cast<ptrdiff_t>(nal.offset),
                       data.begin() + static_cast<ptrdiff_t>(nal.offset + nal.size));
        }
    }
    return out;
}

} // namespace

MediaRecorder::MediaRecorder(Config config)
    : m_config(std::move(config))
{
}

MediaRecorder::~MediaRecorder()
{
    stop();
}

bool MediaRecorder::start()
{
    std::scoped_lock lock(m_mutex);
    if (m_recording.load(std::memory_order_acquire)) {
        return true;
    }
    if (m_config.outputPath.empty() || (!m_config.recordVideo && !m_config.recordAudio)) {
        ELOG_ERROR("MediaRecorder invalid configuration (path=%s)", m_config.outputPath.c_str());
        return false;
    }

    m_headerWritten = false;
    m_hasVideoSpec = false;
    m_hasAudioSpec = false;
    m_hasFirstVideoTs = false;
    m_hasFirstAudioTs = false;
    m_lastVideoPts = -1;
    m_lastAudioPts = -1;
    m_videoFramesWritten.store(0, std::memory_order_release);
    m_audioFramesWritten.store(0, std::memory_order_release);
    m_pending.clear();
    m_recording.store(true, std::memory_order_release);
    return true;
}

void MediaRecorder::stop()
{
    std::scoped_lock lock(m_mutex);
    if (!m_recording.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (!m_headerWritten && !m_pending.empty()) {
        if (ensureHeaderWrittenLocked()) {
            flushPendingLocked();
        }
    }
    m_pending.clear();
    if (m_fmtCtx) {
        if (m_headerWritten) {
            av_write_trailer(m_fmtCtx);
        }
        if (!(m_fmtCtx->oformat->flags & AVFMT_NOFILE) && m_fmtCtx->pb) {
            avio_closep(&m_fmtCtx->pb);
        }
        avformat_free_context(m_fmtCtx);
        m_fmtCtx = nullptr;
    }
    m_videoStream = nullptr;
    m_audioStream = nullptr;
    m_headerWritten = false;
}

void MediaRecorder::onFrame(const Frame& frame)
{
    if (!m_recording.load(std::memory_order_acquire) || !frame.payload || frame.length == 0) {
        return;
    }

    const bool isVid = isVideoFormat(frame.format);
    const bool isAud = isAudioFormat(frame.format);
    if ((isVid && !m_config.recordVideo) || (isAud && !m_config.recordAudio) || (!isVid && !isAud)) {
        return;
    }

    PendingFrame pf;
    pf.isVideo = isVid;
    pf.format = frame.format;
    pf.data.assign(frame.payload, frame.payload + frame.length);
    pf.timestamp = frame.timeStamp;
    if (isVid) {
        pf.width = frame.additionalInfo.video.width;
        pf.height = frame.additionalInfo.video.height;
        pf.isKeyFrame = frame.additionalInfo.video.isKeyFrame;
    } else {
        pf.sampleRate = frame.additionalInfo.audio.sampleRate
                            ? frame.additionalInfo.audio.sampleRate
                            : (frame.format == FRAME_FORMAT_OPUS ? 48000u : 8000u);
        pf.channels = frame.additionalInfo.audio.channels
                          ? frame.additionalInfo.audio.channels
                          : (frame.format == FRAME_FORMAT_OPUS ? 2u : 1u);
    }

    std::scoped_lock lock(m_mutex);
    if (!m_recording.load(std::memory_order_acquire)) {
        return;
    }

    if (!m_headerWritten) {
        if (isVid && !m_hasVideoSpec) {
            m_hasVideoSpec = true;
            m_videoFormat = pf.format;
            m_videoWidth = pf.width ? pf.width : 640;
            m_videoHeight = pf.height ? pf.height : 480;
        } else if (isAud && !m_hasAudioSpec) {
            m_hasAudioSpec = true;
            m_audioFormat = pf.format;
            m_audioSampleRate = pf.sampleRate;
            m_audioChannels = pf.channels;
        }
        m_pending.push_back(std::move(pf));

        const bool wantBoth = m_config.recordVideo && m_config.recordAudio;
        const bool haveBoth = m_hasVideoSpec && m_hasAudioSpec;
        if (!wantBoth || haveBoth || m_pending.size() >= 6) {
            if (ensureHeaderWrittenLocked()) {
                flushPendingLocked();
            }
        }
        return;
    }

    writePacketLocked(pf);
}

bool MediaRecorder::ensureHeaderWrittenLocked()
{
    if (m_headerWritten) {
        return true;
    }
    if (!m_hasVideoSpec && !m_hasAudioSpec) {
        return false;
    }

    const std::string fmtName = inferContainerFormat(m_config.outputPath, m_config.container);
    int ret = avformat_alloc_output_context2(
        &m_fmtCtx, nullptr, fmtName.c_str(), m_config.outputPath.c_str());
    if (ret < 0 || !m_fmtCtx) {
        ELOG_ERROR("Failed to allocate output context for %s (%s)",
                   m_config.outputPath.c_str(), fmtName.c_str());
        return false;
    }

    if (m_hasVideoSpec) {
        m_videoStream = avformat_new_stream(m_fmtCtx, nullptr);
        if (!m_videoStream) {
            return false;
        }
        auto* cp = m_videoStream->codecpar;
        cp->codec_type = AVMEDIA_TYPE_VIDEO;
        cp->codec_id = toCodecId(m_videoFormat);
        cp->width = m_videoWidth;
        cp->height = m_videoHeight;
        cp->format = AV_PIX_FMT_YUV420P;
        m_videoStream->time_base = AVRational{1, 90000};
        if (m_videoFormat == FRAME_FORMAT_H264 || m_videoFormat == FRAME_FORMAT_H265) {
            for (const auto& pf : m_pending) {
                if (!pf.isVideo) {
                    continue;
                }
                auto extra = extractParameterSetsAnnexB(m_videoFormat, pf.data);
                if (!extra.empty()) {
                    cp->extradata = static_cast<uint8_t*>(
                        av_mallocz(extra.size() + AV_INPUT_BUFFER_PADDING_SIZE));
                    if (cp->extradata) {
                        std::memcpy(cp->extradata, extra.data(), extra.size());
                        cp->extradata_size = static_cast<int>(extra.size());
                    }
                    break;
                }
            }
        }
    }

    if (m_hasAudioSpec) {
        m_audioStream = avformat_new_stream(m_fmtCtx, nullptr);
        if (!m_audioStream) {
            return false;
        }
        auto* cp = m_audioStream->codecpar;
        cp->codec_type = AVMEDIA_TYPE_AUDIO;
        cp->codec_id = toCodecId(m_audioFormat);
        cp->sample_rate = static_cast<int>(m_audioSampleRate);
#if LIBAVUTIL_VERSION_MAJOR >= 57
        av_channel_layout_default(&cp->ch_layout, static_cast<int>(m_audioChannels));
#else
        cp->channels = static_cast<int>(m_audioChannels);
        cp->channel_layout = av_get_default_channel_layout(static_cast<int>(m_audioChannels));
#endif
        m_audioStream->time_base = AVRational{1, static_cast<int>(m_audioSampleRate)};
    }

    if (!(m_fmtCtx->oformat->flags & AVFMT_NOFILE)) {
        ret = avio_open(&m_fmtCtx->pb, m_config.outputPath.c_str(), AVIO_FLAG_WRITE);
        if (ret < 0) {
            ELOG_ERROR("Failed to open output file %s: %s",
                       m_config.outputPath.c_str(), ffmpegErrorString(ret).c_str());
            avformat_free_context(m_fmtCtx);
            m_fmtCtx = nullptr;
            return false;
        }
    }

    AVDictionaryHandle opts;
    if (fmtName == "mp4") {
        av_dict_set(opts.out(), "movflags", "frag_keyframe+empty_moov+default_base_moof", 0);
    } else if (fmtName == "hls") {
        const std::filesystem::path playlistPath(m_config.outputPath);
        const std::filesystem::path segmentDir = playlistPath.parent_path();
        if (!segmentDir.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(segmentDir, ec);
        }
        std::string segmentPattern = "segment_%05d.m4s";
        if (!segmentDir.empty()) {
            segmentPattern = (segmentDir / "segment_%05d.m4s").string();
        }
        const std::string segmentTime =
            std::to_string(std::max(1, m_config.hlsSegmentDurationSec));
        av_dict_set(opts.out(), "hls_time", segmentTime.c_str(), 0);
        av_dict_set(opts.out(), "hls_list_size", "0", 0);
        av_dict_set(opts.out(), "hls_playlist_type", "event", 0);
        av_dict_set(opts.out(), "hls_segment_type", "fmp4", 0);
        av_dict_set(opts.out(), "hls_fmp4_init_filename", "init.mp4", 0);
        av_dict_set(opts.out(), "hls_segment_filename", segmentPattern.c_str(), 0);
        av_dict_set(opts.out(), "hls_flags", "independent_segments+temp_file", 0);
    }
    ret = avformat_write_header(m_fmtCtx, opts.out());
    if (ret < 0) {
        ELOG_ERROR("avformat_write_header failed for %s: %s",
                   m_config.outputPath.c_str(), ffmpegErrorString(ret).c_str());
        if (!(m_fmtCtx->oformat->flags & AVFMT_NOFILE) && m_fmtCtx->pb) {
            avio_closep(&m_fmtCtx->pb);
        }
        avformat_free_context(m_fmtCtx);
        m_fmtCtx = nullptr;
        return false;
    }

    m_headerWritten = true;
    return true;
}

void MediaRecorder::flushPendingLocked()
{
    for (const auto& pf : m_pending) {
        writePacketLocked(pf);
    }
    m_pending.clear();
}

bool MediaRecorder::writePacketLocked(const PendingFrame& pf)
{
    if (!m_fmtCtx || !m_headerWritten) {
        return false;
    }
    AVStream* st = pf.isVideo ? m_videoStream : m_audioStream;
    if (!st) {
        return false;
    }

    AVPacketPtr pkt(av_packet_alloc());
    if (!pkt) {
        return false;
    }
    if (av_new_packet(pkt.get(), static_cast<int>(pf.data.size())) < 0) {
        return false;
    }
    std::memcpy(pkt->data, pf.data.data(), pf.data.size());
    pkt->stream_index = st->index;

    AVRational srcTb = pf.isVideo
                           ? AVRational{1, 90000}
                           : AVRational{1, static_cast<int>(m_audioSampleRate)};
    int64_t relTs = 0;
    if (pf.isVideo) {
        if (!m_hasFirstVideoTs) {
            m_hasFirstVideoTs = true;
            m_firstVideoTs = pf.timestamp;
        }
        relTs = static_cast<int64_t>(static_cast<uint32_t>(pf.timestamp - m_firstVideoTs));
        int64_t pts = av_rescale_q(relTs, srcTb, st->time_base);
        if (pts <= m_lastVideoPts) {
            pts = m_lastVideoPts + 1;
        }
        m_lastVideoPts = pts;
        pkt->pts = pts;
        pkt->dts = pts;
        if (pf.isKeyFrame) {
            pkt->flags |= AV_PKT_FLAG_KEY;
        }
    } else {
        if (!m_hasFirstAudioTs) {
            m_hasFirstAudioTs = true;
            m_firstAudioTs = pf.timestamp;
        }
        relTs = static_cast<int64_t>(static_cast<uint32_t>(pf.timestamp - m_firstAudioTs));
        int64_t pts = av_rescale_q(relTs, srcTb, st->time_base);
        if (pts <= m_lastAudioPts) {
            pts = m_lastAudioPts + 1;
        }
        m_lastAudioPts = pts;
        pkt->pts = pts;
        pkt->dts = pts;
        pkt->flags |= AV_PKT_FLAG_KEY;
    }

    const int ret = av_interleaved_write_frame(m_fmtCtx, pkt.get());
    if (ret < 0) {
        return false;
    }
    if (pf.isVideo) {
        m_videoFramesWritten.fetch_add(1, std::memory_order_relaxed);
    } else {
        m_audioFramesWritten.fetch_add(1, std::memory_order_relaxed);
    }
    return true;
}

} // namespace framedag_base

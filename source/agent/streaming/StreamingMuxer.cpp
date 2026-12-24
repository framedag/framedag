// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "StreamingMuxer.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <ranges>
#include <string_view>

#include "FFmpegUtils.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

namespace framedag_streaming {

DEFINE_LOGGER(StreamingMuxer, "framedag.StreamingMuxer");

namespace {

bool isVideoFormat(framedag_base::FrameFormat fmt)
{
    return fmt == framedag_base::FRAME_FORMAT_VP8 || fmt == framedag_base::FRAME_FORMAT_VP9 ||
           fmt == framedag_base::FRAME_FORMAT_H264 || fmt == framedag_base::FRAME_FORMAT_H265 ||
           fmt == framedag_base::FRAME_FORMAT_AV1;
}

bool isAudioFormat(framedag_base::FrameFormat fmt)
{
    return fmt == framedag_base::FRAME_FORMAT_OPUS || fmt == framedag_base::FRAME_FORMAT_PCMU ||
           fmt == framedag_base::FRAME_FORMAT_PCMA;
}

AVCodecID toCodecId(framedag_base::FrameFormat fmt)
{
    switch (fmt) {
        case framedag_base::FRAME_FORMAT_VP8: return AV_CODEC_ID_VP8;
        case framedag_base::FRAME_FORMAT_VP9: return AV_CODEC_ID_VP9;
        case framedag_base::FRAME_FORMAT_H264: return AV_CODEC_ID_H264;
        case framedag_base::FRAME_FORMAT_H265: return AV_CODEC_ID_HEVC;
        case framedag_base::FRAME_FORMAT_AV1: return AV_CODEC_ID_AV1;
        case framedag_base::FRAME_FORMAT_OPUS: return AV_CODEC_ID_OPUS;
        case framedag_base::FRAME_FORMAT_PCMU: return AV_CODEC_ID_PCM_MULAW;
        case framedag_base::FRAME_FORMAT_PCMA: return AV_CODEC_ID_PCM_ALAW;
        default: return AV_CODEC_ID_NONE;
    }
}

std::string toLower(std::string_view s)
{
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string inferMuxerFormat(std::string_view url, std::string_view overrideFmt)
{
    if (!overrideFmt.empty()) {
        std::string f = toLower(overrideFmt);
        if (f == "rtmp" || f == "rtmps") return "flv";
        if (f == "mkv") return "matroska";
        if (f == "ts") return "mpegts";
        return f;
    }
    const std::string lurl = toLower(url);
    if (lurl.starts_with("rtmp://") || lurl.starts_with("rtmps://")) return "flv";
    if (lurl.find(".m3u8") != std::string::npos) return "hls";
    if (lurl.find(".flv") != std::string::npos) return "flv";
    if (lurl.find(".ts") != std::string::npos) return "mpegts";
    if (lurl.find(".mp4") != std::string::npos) return "mp4";
    if (lurl.find(".webm") != std::string::npos) return "webm";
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

std::vector<uint8_t> extractParameterSetsAnnexB(framedag_base::FrameFormat fmt,
                                                const std::vector<uint8_t>& data)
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
        if (fmt == framedag_base::FRAME_FORMAT_H264) {
            const uint8_t t = data[nal.offset] & 0x1F;
            isParam = (t == 7 || t == 8);
        } else if (fmt == framedag_base::FRAME_FORMAT_H265) {
            const uint8_t t = (data[nal.offset] >> 1) & 0x3F;
            isParam = (t == 32 || t == 33 || t == 34);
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

StreamingMuxer::StreamingMuxer(Config config)
    : m_config(std::move(config))
{
    m_resolvedFormat = inferMuxerFormat(m_config.url, m_config.format);
}

StreamingMuxer::~StreamingMuxer()
{
    stop();
}

bool StreamingMuxer::start()
{
    std::scoped_lock lock(m_mutex);
    if (m_running.load(std::memory_order_acquire)) {
        return true;
    }
    if (m_config.url.empty() || (!m_config.muxAudio && !m_config.muxVideo)) {
        return false;
    }
    if (m_config.url.find("://") == std::string::npos) {
        std::filesystem::path p(m_config.url);
        if (p.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(p.parent_path(), ec);
        }
    }

    m_headerWritten = false;
    m_hasVideoSpec = false;
    m_hasAudioSpec = false;
    m_hasFirstVideoTs = false;
    m_hasFirstAudioTs = false;
    m_lastVideoPts = -1;
    m_lastAudioPts = -1;
    m_seenVideoKeyframe = false;
    m_packetsWritten.store(0, std::memory_order_release);
    m_pending.clear();
    m_running.store(true, std::memory_order_release);
    return true;
}

void StreamingMuxer::stop()
{
    std::scoped_lock lock(m_mutex);
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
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

void StreamingMuxer::onFrame(const framedag_base::Frame& frame)
{
    if (!m_running.load(std::memory_order_acquire) || !frame.payload || frame.length == 0) {
        return;
    }
    const bool isVid = isVideoFormat(frame.format);
    const bool isAud = isAudioFormat(frame.format);
    if ((isVid && !m_config.muxVideo) || (isAud && !m_config.muxAudio) || (!isVid && !isAud)) {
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
                            : (frame.format == framedag_base::FRAME_FORMAT_OPUS ? 48000u : 8000u);
        pf.channels = frame.additionalInfo.audio.channels
                          ? frame.additionalInfo.audio.channels
                          : (frame.format == framedag_base::FRAME_FORMAT_OPUS ? 2u : 1u);
    }

    std::scoped_lock lock(m_mutex);
    if (!m_running.load(std::memory_order_acquire)) {
        return;
    }
    if (isVid && (pf.format == framedag_base::FRAME_FORMAT_H264 ||
                  pf.format == framedag_base::FRAME_FORMAT_H265) &&
        !m_seenVideoKeyframe) {
        if (!pf.isKeyFrame) {
            return; // wait for an IDR/keyframe before starting muxing
        }
        m_seenVideoKeyframe = true;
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

        const bool wantBoth = m_config.muxVideo && m_config.muxAudio;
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

bool StreamingMuxer::ensureHeaderWrittenLocked()
{
    if (m_headerWritten) {
        return true;
    }
    if (!m_hasVideoSpec && !m_hasAudioSpec) {
        return false;
    }

    auto fail = [this]() {
        if (m_fmtCtx) {
            if (!(m_fmtCtx->oformat->flags & AVFMT_NOFILE) && m_fmtCtx->pb) {
                avio_closep(&m_fmtCtx->pb);
            }
            avformat_free_context(m_fmtCtx);
            m_fmtCtx = nullptr;
        }
        m_videoStream = nullptr;
        m_audioStream = nullptr;
        return false;
    };

    int ret = avformat_alloc_output_context2(
        &m_fmtCtx, nullptr, m_resolvedFormat.c_str(), m_config.url.c_str());
    if (ret < 0 || !m_fmtCtx) {
        ELOG_ERROR("Failed to allocate output context for %s (%s)",
                   m_config.url.c_str(), m_resolvedFormat.c_str());
        return false;
    }

    if (m_hasVideoSpec) {
        m_videoStream = avformat_new_stream(m_fmtCtx, nullptr);
        if (!m_videoStream) {
            return fail();
        }
        auto* cp = m_videoStream->codecpar;
        cp->codec_type = AVMEDIA_TYPE_VIDEO;
        cp->codec_id = toCodecId(m_videoFormat);
        cp->width = m_videoWidth;
        cp->height = m_videoHeight;
        cp->format = AV_PIX_FMT_YUV420P;
        m_videoStream->time_base = AVRational{1, 90000};

        if ((m_resolvedFormat == "mp4" || m_resolvedFormat == "flv" ||
             m_resolvedFormat == "hls" || m_resolvedFormat == "mpegts") &&
            (m_videoFormat == framedag_base::FRAME_FORMAT_H264 ||
             m_videoFormat == framedag_base::FRAME_FORMAT_H265)) {
            for (const auto& pf : m_pending) {
                if (!pf.isVideo) continue;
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
            return fail();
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
        ret = avio_open(&m_fmtCtx->pb, m_config.url.c_str(), AVIO_FLAG_WRITE);
        if (ret < 0) {
            ELOG_ERROR("avio_open failed for %s: %s",
                       m_config.url.c_str(), framedag_base::ffmpegErrorString(ret).c_str());
            return fail();
        }
    }

    framedag_base::AVDictionaryHandle opts;
    if (m_resolvedFormat == "mp4") {
        av_dict_set(opts.out(), "movflags", "frag_keyframe+empty_moov+default_base_moof", 0);
    } else if (m_resolvedFormat == "hls") {
        av_dict_set_int(opts.out(), "hls_time", std::max(1, m_config.hlsTime), 0);
        av_dict_set_int(opts.out(), "hls_list_size", std::max(0, m_config.hlsListSize), 0);
        std::filesystem::path p(m_config.url);
        if (p.extension() == ".m3u8") {
            const std::string segPattern =
                (p.parent_path() / (p.stem().string() + "_%03d.ts")).string();
            av_dict_set(opts.out(), "hls_segment_filename", segPattern.c_str(), 0);
        }
    }

    ret = avformat_write_header(m_fmtCtx, opts.out());
    if (ret < 0) {
        ELOG_ERROR("avformat_write_header failed for %s (%s): %s",
                   m_config.url.c_str(), m_resolvedFormat.c_str(),
                   framedag_base::ffmpegErrorString(ret).c_str());
        return fail();
    }

    m_headerWritten = true;
    return true;
}

void StreamingMuxer::flushPendingLocked()
{
    for (const auto& pf : m_pending) {
        writePacketLocked(pf);
    }
    m_pending.clear();
}

bool StreamingMuxer::writePacketLocked(const PendingFrame& pf)
{
    if (!m_fmtCtx || !m_headerWritten) {
        return false;
    }
    AVStream* st = pf.isVideo ? m_videoStream : m_audioStream;
    if (!st) {
        return false;
    }

    framedag_base::AVPacketPtr pkt(av_packet_alloc());
    if (!pkt) {
        return false;
    }
    if (av_new_packet(pkt.get(), static_cast<int>(pf.data.size())) < 0) {
        return false;
    }
    std::memcpy(pkt->data, pf.data.data(), pf.data.size());
    pkt->stream_index = st->index;

    if (pf.isVideo) {
        if (!m_hasFirstVideoTs) {
            m_hasFirstVideoTs = true;
            m_firstVideoTs = pf.timestamp;
        }
        const int64_t relTs =
            static_cast<int64_t>(static_cast<uint32_t>(pf.timestamp - m_firstVideoTs));
        int64_t pts = av_rescale_q(relTs, AVRational{1, 90000}, st->time_base);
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
        const int64_t relTs =
            static_cast<int64_t>(static_cast<uint32_t>(pf.timestamp - m_firstAudioTs));
        int64_t pts = av_rescale_q(
            relTs, AVRational{1, static_cast<int>(m_audioSampleRate)}, st->time_base);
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
    m_packetsWritten.fetch_add(1, std::memory_order_relaxed);
    return true;
}

} // namespace framedag_streaming

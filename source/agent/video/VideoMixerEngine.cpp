// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "VideoMixerEngine.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <ranges>
#include <string_view>

namespace framedag_video {

DEFINE_LOGGER(VideoInputNode, "framedag.VideoInputNode");
DEFINE_LOGGER(VideoMixerEngine, "framedag.VideoMixerEngine");

namespace {

std::string toLower(std::string_view s)
{
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

double parseDoublePrefix(std::string_view text)
{
    double value = 0.0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec == std::errc{} && ptr != text.data()) {
        return value;
    }
    const std::string fallback(text);
    return std::strtod(fallback.c_str(), nullptr);
}

constexpr std::array<std::pair<std::string_view, framedag_base::FrameFormat>, 5> kVideoCodecTable{{
    {"vp8", framedag_base::FRAME_FORMAT_VP8},
    {"vp9", framedag_base::FRAME_FORMAT_VP9},
    {"h264", framedag_base::FRAME_FORMAT_H264},
    {"h265", framedag_base::FRAME_FORMAT_H265},
    {"av1", framedag_base::FRAME_FORMAT_AV1},
}};

} // namespace

std::vector<std::string> supportedVideoDecodeCodecs()
{
    std::vector<std::string> out;
    out.reserve(kVideoCodecTable.size());
    for (const auto& [name, fmt] : kVideoCodecTable) {
        if (framedag_base::FFmpegFrameDecoder::supportFormat(fmt)) {
            out.emplace_back(name);
        }
    }
    return out;
}

std::vector<std::string> supportedVideoEncodeCodecs()
{
    std::vector<std::string> out;
    out.reserve(kVideoCodecTable.size());
    for (const auto& [name, fmt] : kVideoCodecTable) {
        if (framedag_base::FFmpegFrameEncoder::supportFormat(fmt)) {
            out.emplace_back(name);
        }
    }
    return out;
}

framedag_base::FrameFormat parseVideoCodec(std::string_view codec)
{
    const std::string lower = toLower(codec);
    const auto it = std::ranges::find_if(kVideoCodecTable, [&](const auto& entry) {
        return entry.first == lower;
    });
    if (it != kVideoCodecTable.end()) {
        return it->second;
    }
    if (lower == "hevc") {
        return framedag_base::FRAME_FORMAT_H265;
    }
    if (lower == "av1x") {
        return framedag_base::FRAME_FORMAT_AV1;
    }
    if (lower == "i420") {
        return framedag_base::FRAME_FORMAT_I420;
    }
    return framedag_base::FRAME_FORMAT_UNKNOWN;
}

uint32_t parseBitrateKbps(std::string_view bitrateSpec,
                          uint32_t width,
                          uint32_t height,
                          uint32_t framerate)
{
    const double baseKbps = std::clamp<double>(
        (static_cast<double>(width) * static_cast<double>(height) *
         static_cast<double>(std::max<uint32_t>(1, framerate))) /
            1000.0 * 0.15,
        200.0, 8000.0);

    if (bitrateSpec.empty() || bitrateSpec == "unspecified") {
        return static_cast<uint32_t>(baseKbps);
    }
    if (bitrateSpec[0] == 'x' || bitrateSpec[0] == 'X') {
        const double factor = parseDoublePrefix(bitrateSpec.substr(1));
        if (factor > 0.0) {
            return static_cast<uint32_t>(std::clamp(baseKbps * factor, 100.0, 16000.0));
        }
    }
    const double val = parseDoublePrefix(bitrateSpec);
    if (val > 0.0) {
        return static_cast<uint32_t>(std::clamp(val, 100.0, 16000.0));
    }
    return static_cast<uint32_t>(baseKbps);
}

// ---------- VideoInputNode ----------

void VideoInputNode::DecodedSink::onFrame(const framedag_base::Frame& frame)
{
    if (!m_parent || !m_parent->isActive()) {
        return;
    }
    if (frame.format != framedag_base::FRAME_FORMAT_I420 || !frame.payload) {
        return;
    }
    const auto* raw = reinterpret_cast<const framedag_base::RawVideoFrame*>(frame.payload);
    if (raw && raw->buffer && m_parent->m_onDecoded) {
        m_parent->m_onDecoded(m_parent->m_streamId, raw->buffer);
    }
}

VideoInputNode::VideoInputNode(std::string streamId,
                               std::string codec,
                               DecodedFrameCallback onDecoded)
    : m_streamId(std::move(streamId))
    , m_codec(std::move(codec))
    , m_onDecoded(std::move(onDecoded))
    , m_decodedSink(std::make_unique<DecodedSink>(this))
{
}

VideoInputNode::~VideoInputNode()
{
    std::scoped_lock lock(m_mutex);
    if (m_decoder && m_decodedSink) {
        m_decoder->removeVideoDestination(m_decodedSink.get());
    }
    m_decoder.reset();
    m_decodedSink.reset();
}

void VideoInputNode::setActive(bool active)
{
    m_active.store(active, std::memory_order_release);
}

void VideoInputNode::requestKeyFrameUpstream()
{
    framedag_base::FeedbackMsg msg(framedag_base::VIDEO_FEEDBACK, framedag_base::REQUEST_KEY_FRAME);
    deliverFeedbackMsg(msg);
}

void VideoInputNode::onFrame(const framedag_base::Frame& frame)
{
    if (!m_active.load(std::memory_order_acquire)) {
        return;
    }
    if (frame.format == framedag_base::FRAME_FORMAT_I420) {
        if (frame.payload) {
            const auto* raw = reinterpret_cast<const framedag_base::RawVideoFrame*>(frame.payload);
            if (raw && raw->buffer && m_onDecoded) {
                m_onDecoded(m_streamId, raw->buffer);
            }
        }
        return;
    }

    if (!frame.payload || frame.length == 0) {
        return;
    }

    std::scoped_lock lock(m_mutex);
    if (!m_decoder || m_decoderFormat != frame.format) {
        if (m_decoder && m_decodedSink) {
            m_decoder->removeVideoDestination(m_decodedSink.get());
        }
        m_decoder = std::make_unique<framedag_base::FFmpegFrameDecoder>();
        if (!m_decoder->init(frame.format)) {
            ELOG_ERROR("Failed to init FFmpegFrameDecoder for stream=%s format=%s",
                       m_streamId.c_str(), framedag_base::getFormatStr(frame.format));
            m_decoder.reset();
            m_decoderFormat = framedag_base::FRAME_FORMAT_UNKNOWN;
            return;
        }
        m_decoderFormat = frame.format;
        m_decoder->addVideoDestination(m_decodedSink.get());
    }
    m_decoder->onFrame(frame);
}

// ---------- OutputFeedbackProxy ----------

OutputFeedbackProxy::OutputFeedbackProxy(
    std::shared_ptr<framedag_base::FFmpegFrameEncoder> encoder,
    int32_t encoderStreamId)
    : m_encoder(std::move(encoder))
    , m_encoderStreamId(encoderStreamId)
{
}

void OutputFeedbackProxy::onFeedback(const framedag_base::FeedbackMsg& msg)
{
    if (!m_encoder || msg.type != framedag_base::VIDEO_FEEDBACK) {
        return;
    }
    const int32_t id = m_encoderStreamId.load(std::memory_order_acquire);
    if (id < 0) {
        return;
    }
    if (msg.cmd == framedag_base::REQUEST_KEY_FRAME) {
        m_encoder->requestKeyFrame(id);
    } else if (msg.cmd == framedag_base::SET_BITRATE) {
        m_encoder->setBitrate(msg.data.kbps, id);
    }
}

// ---------- VideoMixerEngine ----------

VideoMixerEngine::VideoMixerEngine()
    : m_compositor(std::make_unique<SoftVideoCompositor>())
{
}

VideoMixerEngine::~VideoMixerEngine()
{
    deinit();
}

void VideoMixerEngine::notifyLayoutChanged(const framedag::video_agent::VideoLayoutChangeData& data,
                                           const LayoutChangeCallback& cb)
{
    if (cb) {
        cb(data);
    }
}

bool VideoMixerEngine::init(const VideoMixerInitParams& params, LayoutChangeCallback layoutCb)
{
    stop();
    {
        std::scoped_lock lock(m_mutex);
        m_params = params;
        m_layoutCb = std::move(layoutCb);
        m_layoutEngine.reset();
        m_layoutEngine.configure(params.maxInput, params.fitPolicy, params.layoutTemplates);
        m_compositor->configure(params.width, params.height, params.framerate,
                                params.bgColor, params.fitPolicy);
        m_compositor->updateLayout(m_layoutEngine.currentLayout());
    }
    start();
    return true;
}

void VideoMixerEngine::deinit()
{
    stop();
    std::scoped_lock lock(m_mutex);
    for (auto& [fmt, enc] : m_encoders) {
        (void)fmt;
        if (enc && m_compositor) {
            m_compositor->removeVideoDestination(enc.get());
        }
    }
    m_outputs.clear();
    m_encoders.clear();
    for (auto& [id, input] : m_inputs) {
        (void)id;
        if (m_compositor) {
            m_compositor->removeInput(id);
        }
    }
    m_inputs.clear();
    m_layoutEngine.reset();
    if (m_compositor) {
        m_compositor->updateLayout({});
    }
    m_layoutCb = nullptr;
}

void VideoMixerEngine::start()
{
    if (m_compositor) {
        m_compositor->start();
    }
}

void VideoMixerEngine::stop()
{
    if (m_compositor) {
        m_compositor->stop();
    }
}

std::shared_ptr<VideoInputNode> VideoMixerEngine::addInput(const std::string& streamId,
                                                           const std::string& codec)
{
    if (streamId.empty()) {
        return nullptr;
    }
    std::shared_ptr<VideoInputNode> node;
    framedag::video_agent::VideoLayoutChangeData layoutMsg;
    LayoutChangeCallback cb;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_inputs.find(streamId);
        if (it != m_inputs.end()) {
            return it->second;
        }
        if (!m_layoutEngine.addStream(streamId)) {
            ELOG_WARN("Video mixer maxInput reached, cannot add stream=%s", streamId.c_str());
            return nullptr;
        }
        node = std::make_shared<VideoInputNode>(
            streamId,
            codec,
            [comp = m_compositor.get()](const std::string& id,
                                        std::shared_ptr<framedag_base::I420Buffer> buf) {
                if (comp) {
                    comp->pushInputFrame(id, std::move(buf));
                }
            });
        m_inputs.emplace(streamId, node);
        m_compositor->updateLayout(m_layoutEngine.currentLayout());
        layoutMsg = m_layoutEngine.toProto(m_params.owner, m_params.label, m_params.domain);
        cb = m_layoutCb;
    }
    ELOG_INFO("Video input added: stream=%s codec=%s", streamId.c_str(), codec.c_str());
    notifyLayoutChanged(layoutMsg, cb);
    return node;
}

std::shared_ptr<VideoInputNode> VideoMixerEngine::getInput(const std::string& streamId)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_inputs.find(streamId);
    return (it != m_inputs.end()) ? it->second : nullptr;
}

bool VideoMixerEngine::removeInput(const std::string& streamId)
{
    framedag::video_agent::VideoLayoutChangeData layoutMsg;
    LayoutChangeCallback cb;
    bool removed = false;
    {
        std::scoped_lock lock(m_mutex);
        removed = m_inputs.erase(streamId) > 0;
        if (removed) {
            m_compositor->removeInput(streamId);
            [[maybe_unused]] const bool layoutRemoved = m_layoutEngine.removeStream(streamId);
            m_compositor->updateLayout(m_layoutEngine.currentLayout());
            layoutMsg = m_layoutEngine.toProto(m_params.owner, m_params.label, m_params.domain);
            cb = m_layoutCb;
        }
    }
    if (removed) {
        notifyLayoutChanged(layoutMsg, cb);
    }
    return removed;
}

bool VideoMixerEngine::setInputActive(const std::string& streamId, bool active)
{
    std::shared_ptr<VideoInputNode> node;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_inputs.find(streamId);
        if (it == m_inputs.end()) {
            return false;
        }
        node = it->second;
        m_compositor->setInputActive(streamId, active);
    }
    node->setActive(active);
    return true;
}

std::optional<std::string> VideoMixerEngine::getRegion(const std::string& streamId) const
{
    std::scoped_lock lock(m_mutex);
    return m_layoutEngine.getRegion(streamId);
}

bool VideoMixerEngine::setRegion(const std::string& streamId, const std::string& regionId)
{
    framedag::video_agent::VideoLayoutChangeData layoutMsg;
    LayoutChangeCallback cb;
    {
        std::scoped_lock lock(m_mutex);
        if (!m_layoutEngine.setRegion(streamId, regionId)) {
            return false;
        }
        m_compositor->updateLayout(m_layoutEngine.currentLayout());
        layoutMsg = m_layoutEngine.toProto(m_params.owner, m_params.label, m_params.domain);
        cb = m_layoutCb;
    }
    notifyLayoutChanged(layoutMsg, cb);
    return true;
}

bool VideoMixerEngine::setPrimary(const std::string& streamId)
{
    framedag::video_agent::VideoLayoutChangeData layoutMsg;
    LayoutChangeCallback cb;
    {
        std::scoped_lock lock(m_mutex);
        if (!m_layoutEngine.setPrimary(streamId)) {
            return false;
        }
        m_compositor->updateLayout(m_layoutEngine.currentLayout());
        layoutMsg = m_layoutEngine.toProto(m_params.owner, m_params.label, m_params.domain);
        cb = m_layoutCb;
    }
    notifyLayoutChanged(layoutMsg, cb);
    return true;
}

framedag::video_agent::VideoLayoutChangeData VideoMixerEngine::setLayout(
    const framedag::video_agent::LayoutData& layoutData)
{
    std::vector<RegionSpec> regions;
    regions.reserve(static_cast<size_t>(layoutData.regions_size()));
    for (const auto& rm : layoutData.regions()) {
        regions.push_back(VideoLayoutEngine::regionMapFromProto(rm));
    }

    framedag::video_agent::VideoLayoutChangeData layoutMsg;
    LayoutChangeCallback cb;
    {
        std::scoped_lock lock(m_mutex);
        m_layoutEngine.setLayout(regions);
        m_compositor->updateLayout(m_layoutEngine.currentLayout());
        layoutMsg = m_layoutEngine.toProto(m_params.owner, m_params.label, m_params.domain);
        cb = m_layoutCb;
    }
    notifyLayoutChanged(layoutMsg, cb);
    return layoutMsg;
}

std::optional<GeneratedOutput> VideoMixerEngine::generateOutput(
    const GenerateOutputParams& params,
    const std::string& preferredId)
{
    const auto fmt = parseVideoCodec(params.codec);
    if (fmt == framedag_base::FRAME_FORMAT_UNKNOWN ||
        !framedag_base::FFmpegFrameEncoder::supportFormat(fmt)) {
        ELOG_ERROR("Unsupported video output codec: %s", params.codec.c_str());
        return std::nullopt;
    }

    std::scoped_lock lock(m_mutex);
    GenerateOutputParams resolved = params;
    resolved.width = params.width > 0 ? (params.width & ~1u) : m_params.width;
    resolved.height = params.height > 0 ? (params.height & ~1u) : m_params.height;
    resolved.framerate = params.framerate > 0 ? params.framerate : m_params.framerate;
    resolved.keyFrameInterval =
        params.keyFrameInterval > 0 ? params.keyFrameInterval : m_params.keyFrameInterval;
    if (resolved.bitrateKbps == 0) {
        resolved.bitrateKbps = parseBitrateKbps("", resolved.width, resolved.height, resolved.framerate);
    }

    std::shared_ptr<framedag_base::FFmpegFrameEncoder> encoder;
    auto encIt = m_encoders.find(fmt);
    bool newlyAdded = false;
    if (encIt == m_encoders.end()) {
        encoder = std::make_shared<framedag_base::FFmpegFrameEncoder>(fmt);
        m_encoders.emplace(fmt, encoder);
        newlyAdded = true;
    } else {
        encoder = encIt->second;
    }

    std::string streamId = preferredId;
    if (streamId.empty()) {
        streamId = "video-out-" + std::to_string(m_nextOutputId++);
    }

    auto proxy = std::make_shared<OutputFeedbackProxy>(encoder, -1);
    const int32_t encStreamId = encoder->generateStream(
        resolved.width,
        resolved.height,
        resolved.framerate,
        resolved.bitrateKbps,
        resolved.keyFrameInterval,
        proxy.get());
    if (encStreamId < 0) {
        if (newlyAdded) {
            m_encoders.erase(fmt);
        }
        return std::nullopt;
    }
    proxy->setEncoderStreamId(encStreamId);

    OutputEntry entry;
    entry.streamId = streamId;
    entry.format = fmt;
    entry.encoderStreamId = encStreamId;
    entry.proxy = proxy;
    m_outputs[streamId] = std::move(entry);

    if (newlyAdded) {
        m_compositor->addVideoDestination(encoder.get());
    }

    ELOG_INFO("Video output generated: stream=%s codec=%s %ux%u@%ufps %ukbps",
              streamId.c_str(), resolved.codec.c_str(), resolved.width,
              resolved.height, resolved.framerate, resolved.bitrateKbps);
    return GeneratedOutput{streamId, resolved};
}

bool VideoMixerEngine::degenerateOutput(const std::string& streamId)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_outputs.find(streamId);
    if (it == m_outputs.end()) {
        return false;
    }
    const auto fmt = it->second.format;
    const int32_t encStreamId = it->second.encoderStreamId;
    m_outputs.erase(it);

    auto encIt = m_encoders.find(fmt);
    if (encIt != m_encoders.end() && encIt->second) {
        encIt->second->degenerateStream(encStreamId);
        if (encIt->second->isIdle()) {
            m_compositor->removeVideoDestination(encIt->second.get());
            m_encoders.erase(encIt);
        }
    }
    return true;
}

bool VideoMixerEngine::forceKeyFrame(const std::string& streamId)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_outputs.find(streamId);
    if (it != m_outputs.end()) {
        auto encIt = m_encoders.find(it->second.format);
        if (encIt != m_encoders.end() && encIt->second) {
            encIt->second->requestKeyFrame(it->second.encoderStreamId);
            return true;
        }
    }
    // Also allow forcing keyframe on an input stream upstream.
    auto inIt = m_inputs.find(streamId);
    if (inIt != m_inputs.end() && inIt->second) {
        inIt->second->requestKeyFrameUpstream();
        return true;
    }
    return false;
}

framedag_base::FrameSource* VideoMixerEngine::getOutputSource(const std::string& streamId)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_outputs.find(streamId);
    if (it == m_outputs.end() || !it->second.proxy) {
        return nullptr;
    }
    return it->second.proxy.get();
}

} // namespace framedag_video

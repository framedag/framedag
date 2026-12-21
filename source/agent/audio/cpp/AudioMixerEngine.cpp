// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "AudioMixerEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace owt_audio {

DEFINE_LOGGER(AudioInputNode, "owt.AudioInputNode");
DEFINE_LOGGER(AudioMixerEngine, "owt.AudioMixerEngine");

namespace {

constexpr double kVadNoiseFloorRms = 200.0;

double computePcmRms(const int16_t* samples, size_t count)
{
    if (!samples || count == 0) {
        return 0.0;
    }
    double sumSq = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const double v = static_cast<double>(samples[i]);
        sumSq += v * v;
    }
    return std::sqrt(sumSq / static_cast<double>(count));
}

} // namespace

// ---------- AudioInputNode ----------

AudioInputNode::AudioInputNode(std::string streamId, std::string ownerId, std::string codec)
    : m_streamId(std::move(streamId))
    , m_ownerId(std::move(ownerId))
    , m_codec(std::move(codec))
{
    const auto fmt = parseAudioCodec(m_codec);
    if (fmt != owt_base::FRAME_FORMAT_UNKNOWN) {
        m_decoder.init(fmt);
    }
}

void AudioInputNode::setActive(bool active)
{
    m_active.store(active, std::memory_order_release);
    if (!active) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingPcm.clear();
        m_fifo.clear();
        m_lastRms.store(0.0, std::memory_order_release);
    }
}

void AudioInputNode::onFrame(const owt_base::Frame& frame)
{
    if (!m_active.load(std::memory_order_acquire)) {
        return;
    }
    if (!frame.payload || frame.length == 0) {
        return;
    }
    if (frame.format == owt_base::FRAME_FORMAT_UNKNOWN) {
        return;
    }

    std::vector<int16_t> decoded;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_decoder.isInitialized() || m_decoder.format() != frame.format) {
            if (!m_decoder.init(frame.format)) {
                ELOG_WARN("Failed to initialize audio decoder for stream=%s format=%s",
                          m_streamId.c_str(), owt_base::getFormatStr(frame.format));
                return;
            }
            m_codec = audioFormatToCodecString(frame.format);
        }
        if (!m_decoder.decode(frame.payload, frame.length, decoded) || decoded.empty()) {
            return;
        }
        m_pendingPcm.insert(m_pendingPcm.end(), decoded.begin(), decoded.end());

        while (m_pendingPcm.size() >= kMixInterleavedSamples) {
            std::array<int16_t, kMixInterleavedSamples> chunk{};
            std::memcpy(chunk.data(),
                        m_pendingPcm.data(),
                        kMixInterleavedSamples * sizeof(int16_t));
            m_pendingPcm.erase(
                m_pendingPcm.begin(),
                m_pendingPcm.begin() + static_cast<std::ptrdiff_t>(kMixInterleavedSamples));
            if (m_fifo.size() >= kMaxQueuedFrames) {
                m_fifo.pop_front();
            }
            m_fifo.push_back(chunk);
        }
    }
}

bool AudioInputNode::popFrame(std::array<int16_t, kMixInterleavedSamples>& out, double& outRms)
{
    if (!m_active.load(std::memory_order_acquire)) {
        outRms = 0.0;
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fifo.empty()) {
        outRms = 0.0;
        return false;
    }
    out = m_fifo.front();
    m_fifo.pop_front();
    outRms = computePcmRms(out.data(), out.size());
    m_lastRms.store(outRms, std::memory_order_release);
    return true;
}

// ---------- AudioMixerEngine ----------

AudioMixerEngine::AudioMixerEngine() = default;

AudioMixerEngine::~AudioMixerEngine()
{
    deinit();
}

bool AudioMixerEngine::init(const std::string& domain,
                            const std::string& label,
                            VadCallback vadCb)
{
    stop();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_domain = domain;
        m_label = label;
        m_vadCallback = std::move(vadCb);
        m_timestamp = 0;
        m_vadElapsedMs = 0;
        m_lastActiveStreamId.clear();
        m_vadPeakRms.clear();
        m_initialized.store(true, std::memory_order_release);
    }
    start();
    return true;
}

void AudioMixerEngine::deinit()
{
    stop();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_inputs.clear();
    m_outputs.clear();
    m_vadPeakRms.clear();
    m_lastActiveStreamId.clear();
    m_vadEnabled = false;
    m_vadElapsedMs = 0;
    m_vadCallback = nullptr;
    m_initialized.store(false, std::memory_order_release);
}

void AudioMixerEngine::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    m_mixerThread = std::thread(&AudioMixerEngine::mixerLoop, this);
}

void AudioMixerEngine::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    m_loopCv.notify_all();
    if (m_mixerThread.joinable()) {
        m_mixerThread.join();
    }
}

std::shared_ptr<AudioInputNode> AudioMixerEngine::addInput(const std::string& streamId,
                                                           const std::string& ownerId,
                                                           const std::string& codec)
{
    if (streamId.empty()) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_inputs.find(streamId);
    if (it != m_inputs.end()) {
        return it->second;
    }
    auto node = std::make_shared<AudioInputNode>(streamId, ownerId, codec);
    m_inputs.emplace(streamId, node);
    ELOG_INFO("Audio input added: stream=%s owner=%s codec=%s",
              streamId.c_str(), ownerId.c_str(), codec.c_str());
    return node;
}

std::shared_ptr<AudioInputNode> AudioMixerEngine::getInput(const std::string& streamId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_inputs.find(streamId);
    return (it != m_inputs.end()) ? it->second : nullptr;
}

bool AudioMixerEngine::removeInput(const std::string& streamId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vadPeakRms.erase(streamId);
    return m_inputs.erase(streamId) > 0;
}

bool AudioMixerEngine::setInputActive(const std::string& streamId, bool active)
{
    std::shared_ptr<AudioInputNode> node;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_inputs.find(streamId);
        if (it == m_inputs.end()) {
            return false;
        }
        node = it->second;
    }
    node->setActive(active);
    return true;
}

std::string AudioMixerEngine::addOutput(const std::string& forWhom,
                                        const std::string& codec,
                                        const std::string& preferredId)
{
    const auto fmt = parseAudioCodec(codec.empty() ? "opus_48000_2" : codec);
    if (fmt == owt_base::FRAME_FORMAT_UNKNOWN) {
        ELOG_ERROR("Unsupported audio output codec: %s", codec.c_str());
        return "";
    }

    auto encoder = std::make_unique<AudioEncoder>();
    if (!encoder->init(fmt)) {
        ELOG_ERROR("Failed to initialize audio output encoder for codec: %s", codec.c_str());
        return "";
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    std::string streamId = preferredId;
    if (streamId.empty()) {
        streamId = "audio-out-" + std::to_string(m_nextOutputId++);
    }
    auto out = std::make_shared<AudioMixOutputInfo>();
    out->streamId = streamId;
    out->forWhom = forWhom;
    out->format = fmt;
    out->codec = audioFormatToCodecString(fmt);
    out->multicaster = std::make_shared<owt_base::MediaFrameMulticaster>();
    out->encoder = std::move(encoder);
    m_outputs[streamId] = out;

    ELOG_INFO("Audio output added: stream=%s forWhom=%s codec=%s",
              streamId.c_str(), forWhom.c_str(), out->codec.c_str());
    return streamId;
}

bool AudioMixerEngine::removeOutput(const std::string& streamId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_outputs.erase(streamId) > 0;
}

owt_base::FrameSource* AudioMixerEngine::getOutputSource(const std::string& streamId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_outputs.find(streamId);
    if (it == m_outputs.end() || !it->second->multicaster) {
        return nullptr;
    }
    return it->second->multicaster.get();
}

void AudioMixerEngine::enableVad(int periodMs)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vadEnabled = periodMs > 0;
    m_vadPeriodMs = periodMs > 0 ? periodMs : 1000;
    m_vadElapsedMs = 0;
    m_vadPeakRms.clear();
}

void AudioMixerEngine::resetVad()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vadElapsedMs = 0;
    m_lastActiveStreamId.clear();
    m_vadPeakRms.clear();
}

double AudioMixerEngine::computeRms(const int16_t* samples, size_t count)
{
    return computePcmRms(samples, count);
}

uint8_t AudioMixerEngine::rmsToAudioLevel(double rms)
{
    if (rms <= 1.0) {
        return 127;
    }
    const double db = 20.0 * std::log10(rms / 32768.0);
    const double level = std::clamp(-db, 0.0, 127.0);
    return static_cast<uint8_t>(level);
}

void AudioMixerEngine::mixOnce()
{
    struct PoppedInput {
        std::string streamId;
        std::string ownerId;
        std::string codec;
        std::array<int16_t, kMixInterleavedSamples> pcm{};
        double rms = 0.0;
    };

    struct DeliveryItem {
        std::shared_ptr<owt_base::MediaFrameMulticaster> multicaster;
        owt_base::FrameFormat format = owt_base::FRAME_FORMAT_OPUS;
        std::vector<uint8_t> payload;
        uint32_t timestamp = 0;
        uint8_t voice = 0;
        uint8_t audioLevel = 127;
    };

    std::vector<DeliveryItem> deliveries;
    bool fireVad = false;
    std::string vadStreamId;
    std::string vadOwner;
    std::string vadCodec;
    VadCallback vadCb;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<PoppedInput> popped;
        popped.reserve(m_inputs.size());

        for (auto& [id, node] : m_inputs) {
            if (!node || !node->isActive()) {
                continue;
            }
            PoppedInput item;
            if (node->popFrame(item.pcm, item.rms)) {
                item.streamId = node->streamId();
                item.ownerId = node->ownerId();
                item.codec = node->codec();
                popped.push_back(std::move(item));
            }
        }

        // Accumulate VAD energy even if no outputs are registered yet.
        if (m_vadEnabled && m_vadPeriodMs > 0) {
            for (const auto& in : popped) {
                auto& peak = m_vadPeakRms[in.streamId];
                peak = std::max(peak, in.rms);
            }
            m_vadElapsedMs += kMixFrameMs;
            if (m_vadElapsedMs >= m_vadPeriodMs) {
                m_vadElapsedMs = 0;
                double bestRms = kVadNoiseFloorRms;
                std::string bestId;
                for (const auto& [id, peak] : m_vadPeakRms) {
                    if (peak > bestRms && m_inputs.count(id) > 0) {
                        bestRms = peak;
                        bestId = id;
                    }
                }
                m_vadPeakRms.clear();
                if (!bestId.empty() && bestId != m_lastActiveStreamId) {
                    m_lastActiveStreamId = bestId;
                    auto it = m_inputs.find(bestId);
                    if (it != m_inputs.end() && m_vadCallback) {
                        fireVad = true;
                        vadStreamId = bestId;
                        vadOwner = it->second->ownerId();
                        vadCodec = it->second->codec();
                        vadCb = m_vadCallback;
                    }
                }
            }
        }

        if (popped.empty()) {
            return;
        }

        std::array<int32_t, kMixInterleavedSamples> totalSum{};
        for (const auto& in : popped) {
            for (size_t i = 0; i < kMixInterleavedSamples; ++i) {
                totalSum[i] += static_cast<int32_t>(in.pcm[i]);
            }
        }

        const uint32_t ts = m_timestamp;
        m_timestamp += static_cast<uint32_t>(kMixSamplesPerChannel);

        deliveries.reserve(m_outputs.size());
        for (auto& [outId, out] : m_outputs) {
            (void)outId;
            if (!out || !out->multicaster || !out->encoder) {
                continue;
            }
            std::array<int16_t, kMixInterleavedSamples> mixed{};
            for (size_t i = 0; i < kMixInterleavedSamples; ++i) {
                mixed[i] = static_cast<int16_t>(std::clamp(totalSum[i], -32768, 32767));
            }
            if (!out->forWhom.empty()) {
                // Mix-minus: subtract all inputs belonging to this recipient's ownerId.
                std::array<int32_t, kMixInterleavedSamples> minusSum = totalSum;
                bool subtracted = false;
                for (const auto& in : popped) {
                    if (in.ownerId == out->forWhom) {
                        subtracted = true;
                        for (size_t i = 0; i < kMixInterleavedSamples; ++i) {
                            minusSum[i] -= static_cast<int32_t>(in.pcm[i]);
                        }
                    }
                }
                if (subtracted) {
                    for (size_t i = 0; i < kMixInterleavedSamples; ++i) {
                        mixed[i] = static_cast<int16_t>(std::clamp(minusSum[i], -32768, 32767));
                    }
                }
            }

            const double mixRms = computePcmRms(mixed.data(), mixed.size());
            DeliveryItem d;
            d.multicaster = out->multicaster;
            d.format = out->format;
            d.timestamp = ts;
            d.voice = (mixRms > kVadNoiseFloorRms) ? 1 : 0;
            d.audioLevel = rmsToAudioLevel(mixRms);
            if (out->encoder->encode(mixed.data(), kMixSamplesPerChannel, d.payload) &&
                !d.payload.empty()) {
                deliveries.push_back(std::move(d));
            }
        }
    }

    for (auto& d : deliveries) {
        owt_base::Frame frame{};
        frame.format = d.format;
        frame.payload = d.payload.data();
        frame.length = static_cast<uint32_t>(d.payload.size());
        frame.timeStamp = d.timestamp;
        frame.additionalInfo.audio.isRtpPacket = 0;
        frame.additionalInfo.audio.nbSamples = static_cast<uint32_t>(kMixSamplesPerChannel);
        frame.additionalInfo.audio.sampleRate = static_cast<uint32_t>(kMixSampleRate);
        frame.additionalInfo.audio.channels = static_cast<uint8_t>(kMixChannels);
        frame.additionalInfo.audio.voice = d.voice;
        frame.additionalInfo.audio.audioLevel = d.audioLevel;
        d.multicaster->onFrame(frame);
    }

    if (fireVad && vadCb) {
        vadCb(vadStreamId, vadOwner, vadCodec);
    }
}

void AudioMixerEngine::mixerLoop()
{
    auto nextTick = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(kMixFrameMs);
    while (m_running.load(std::memory_order_acquire)) {
        {
            std::unique_lock<std::mutex> lock(m_loopMutex);
            m_loopCv.wait_until(lock, nextTick, [this] {
                return !m_running.load(std::memory_order_acquire);
            });
        }
        if (!m_running.load(std::memory_order_acquire)) {
            break;
        }
        mixOnce();
        nextTick += std::chrono::milliseconds(kMixFrameMs);
        const auto now = std::chrono::steady_clock::now();
        if (nextTick < now - std::chrono::milliseconds(kMixFrameMs * 2)) {
            nextTick = now + std::chrono::milliseconds(kMixFrameMs);
        }
    }
}

} // namespace owt_audio

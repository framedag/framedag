// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "WebRtcTransport.h"

#include <algorithm>
#include <chrono>
#include <array>
#include <cctype>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

#include <SsrcGenerator.h>
#include <rtputils.h>

namespace framedag_webrtc {

DEFINE_LOGGER(WebRtcTransport, "framedag.WebRtcTransport");

namespace {

uint32_t readU32Be(const uint8_t* p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

template <size_t N>
void copyCString(char (&dst)[N], std::string_view src) noexcept
{
    const size_t count = std::min(src.size(), N - 1);
    std::copy_n(src.data(), count, dst);
    dst[count] = '\0';
}

bool isRtcpPacketBytes(const uint8_t* data, size_t len)
{
    if (!data || len < 12) {
        return false;
    }
    const uint8_t pt = data[1];
    return pt >= 192 && pt <= 223;
}

void remapRtpPayloadType(uint8_t* data, size_t len, int fromPt, int toPt)
{
    if (!data || len < 12 || fromPt < 0 || toPt < 0 || fromPt == toPt) {
        return;
    }
    const uint8_t marker = data[1] & 0x80;
    const uint8_t pt = data[1] & 0x7F;
    if (pt == static_cast<uint8_t>(fromPt)) {
        data[1] = static_cast<uint8_t>(marker | (toPt & 0x7F));
    }
}

size_t computeRtpHeaderLength(const uint8_t* data, size_t len)
{
    if (!data || len < 12) {
        return len;
    }
    const uint8_t cc = data[0] & 0x0F;
    const bool hasExt = (data[0] & 0x10) != 0;
    size_t offset = 12 + static_cast<size_t>(cc) * 4;
    if (offset > len) {
        return len;
    }
    if (hasExt) {
        if (offset + 4 > len) {
            return len;
        }
        const uint16_t extWords =
            static_cast<uint16_t>((static_cast<uint16_t>(data[offset + 2]) << 8) | data[offset + 3]);
        offset += 4 + static_cast<size_t>(extWords) * 4;
        if (offset > len) {
            return len;
        }
    }
    return offset;
}

void writeU32Be(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

void buildRtcpPli(std::array<uint8_t, 12>& out, uint32_t senderSsrc, uint32_t mediaSsrc)
{
    out[0] = 0x81; // V=2, P=0, FMT=1 (PLI)
    out[1] = 206;  // PT=PSFB
    out[2] = 0x00;
    out[3] = 0x02; // length = 2 (12 bytes total)
    writeU32Be(out.data() + 4, senderSsrc);
    writeU32Be(out.data() + 8, mediaSsrc);
}

std::string extractRtpRid(const uint8_t* data, size_t len, int ridExtId)
{
    if (!data || len < 16 || ridExtId <= 0) {
        return {};
    }
    const bool hasExt = (data[0] & 0x10) != 0;
    if (!hasExt) {
        return {};
    }
    const uint8_t cc = data[0] & 0x0F;
    size_t offset = 12 + static_cast<size_t>(cc) * 4;
    if (offset + 4 > len) {
        return {};
    }
    const uint16_t profile =
        static_cast<uint16_t>((static_cast<uint16_t>(data[offset]) << 8) | data[offset + 1]);
    const uint16_t extWords =
        static_cast<uint16_t>((static_cast<uint16_t>(data[offset + 2]) << 8) | data[offset + 3]);
    offset += 4;
    const size_t extEnd = offset + static_cast<size_t>(extWords) * 4;
    if (extEnd > len) {
        return {};
    }
    if (profile == 0xBEDE) {
        // RFC 8285 1-byte header extension
        while (offset < extEnd) {
            const uint8_t b = data[offset++];
            if (b == 0) {
                continue; // padding
            }
            const int id = (b >> 4) & 0x0F;
            if (id == 15) {
                break; // reserved terminator
            }
            const size_t elemLen = static_cast<size_t>((b & 0x0F) + 1);
            if (offset + elemLen > extEnd) {
                break;
            }
            if (id == ridExtId) {
                return std::string(reinterpret_cast<const char*>(data + offset), elemLen);
            }
            offset += elemLen;
        }
    } else if ((profile & 0xFFF0) == 0x1000) {
        // RFC 8285 2-byte header extension
        while (offset + 1 < extEnd) {
            const uint8_t id = data[offset++];
            if (id == 0) {
                continue;
            }
            const size_t elemLen = data[offset++];
            if (offset + elemLen > extEnd) {
                break;
            }
            if (static_cast<int>(id) == ridExtId) {
                return std::string(reinterpret_cast<const char*>(data + offset), elemLen);
            }
            offset += elemLen;
        }
    }
    return {};
}

std::string upperCopy(std::string_view s)
{
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

} // namespace

// ============================================================================
// Track Bridge Implementations
// ============================================================================

class WebRtcTransport::InboundVideoTrack final : public framedag_base::FrameSource,
                                                  public rtc_adapter::AdapterFrameListener,
                                                  public rtc_adapter::AdapterStatsListener,
                                                  public rtc_adapter::AdapterDataListener {
public:
    InboundVideoTrack(WebRtcTransport* parent,
                      std::string trackId,
                      rtc_adapter::RtcAdapter* adapter,
                      uint32_t initialSsrc,
                      int negotiatedPt,
                      framedag_base::FrameFormat format,
                      int transportCcExtId,
                      int ridExtId = 0,
                      std::vector<std::string> rids = {})
        : m_parent(parent)
        , m_trackId(std::move(trackId))
        , m_adapter(adapter)
        , m_negotiatedPt(negotiatedPt)
        , m_internalPt(formatToInternalPt(format))
        , m_format(format)
        , m_transportCcExtId(transportCcExtId)
        , m_ridExtId(ridExtId)
        , m_expectedRids(std::move(rids))
    {
        if (initialSsrc != 0) {
            ensureReceiverForSsrc(initialSsrc, "");
        }
    }

    ~InboundVideoTrack() override
    {
        std::scoped_lock lock(m_layerMutex);
        for (auto& [ssrc, layer] : m_layers) {
            (void)ssrc;
            if (m_adapter && layer.receiver) {
                m_adapter->destroyVideoReceiver(layer.receiver);
                layer.receiver = nullptr;
            }
        }
        m_layers.clear();
    }

    void setEnabled(bool enabled) { m_enabled.store(enabled, std::memory_order_release); }

    void setPreferredRid(const std::string& rid)
    {
        uint32_t targetSsrc = 0;
        {
            std::scoped_lock lock(m_layerMutex);
            m_preferredRid = rid;
            for (const auto& [ssrc, layer] : m_layers) {
                if (layer.rid == rid) {
                    m_activeSsrc = ssrc;
                    targetSsrc = ssrc;
                    break;
                }
            }
        }
        if (targetSsrc != 0) {
            sendPliForSsrc(targetSsrc);
        }
    }

    void setPreferredLayers(int spatialId, int temporalId)
    {
        std::scoped_lock lock(m_layerMutex);
        m_preferredSpatialId = spatialId;
        m_preferredTemporalId = temporalId;
        for (auto& [ssrc, layer] : m_layers) {
            (void)ssrc;
            if (layer.receiver) {
                layer.receiver->setPreferredLayers(spatialId, temporalId);
            }
        }
    }

    uint32_t activeSsrc() const
    {
        std::scoped_lock lock(m_layerMutex);
        return m_activeSsrc;
    }

    void onRtp(const uint8_t* data, size_t len)
    {
        if (!m_enabled.load(std::memory_order_acquire) || !data || len < 12) {
            return;
        }
        const uint32_t ssrc = readU32Be(data + 8);
        const std::string rid = extractRtpRid(data, len, m_ridExtId);
        rtc_adapter::VideoReceiveAdapter* receiver = ensureReceiverForSsrc(ssrc, rid);
        if (!receiver) {
            return;
        }
        std::vector<uint8_t> buf(data, data + len);
        remapRtpPayloadType(buf.data(), buf.size(), m_negotiatedPt, m_internalPt);
        receiver->onRtpData(reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()));
    }

    void onFeedback(const framedag_base::FeedbackMsg& msg) override
    {
        if (msg.type == framedag_base::VIDEO_FEEDBACK &&
            msg.cmd == framedag_base::REQUEST_KEY_FRAME) {
            uint32_t targetSsrc = 0;
            {
                std::scoped_lock lock(m_layerMutex);
                targetSsrc = m_activeSsrc;
                if (targetSsrc != 0) {
                    auto it = m_layers.find(targetSsrc);
                    if (it != m_layers.end() && it->second.receiver) {
                        it->second.receiver->requestKeyFrame();
                    }
                } else {
                    for (auto& [ssrc, layer] : m_layers) {
                        (void)ssrc;
                        if (layer.receiver) {
                            layer.receiver->requestKeyFrame();
                        }
                    }
                }
            }
            if (targetSsrc != 0) {
                sendPliForSsrc(targetSsrc);
            }
        }
    }

    void onAdapterFrame(const framedag_base::Frame& frame) override
    {
        if (!m_enabled.load(std::memory_order_acquire)) {
            return;
        }
        deliverFrame(frame);
    }

    void onAdapterStats(const rtc_adapter::AdapterStats& stat) override
    {
        if (m_parent && m_parent->m_callbacks.onMediaUpdate) {
            m_parent->m_callbacks.onMediaUpdate(
                m_trackId, stat.width, stat.height, framedag_base::getFormatStr(stat.format));
        }
    }

    void onAdapterData(char* data, int len) override
    {
        if (m_parent && data && len > 0) {
            m_parent->sendRawRtcp(std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(len)));
        }
    }

private:
    struct Layer {
        rtc_adapter::VideoReceiveAdapter* receiver = nullptr;
        std::string rid;
        std::unique_ptr<rtc_adapter::AdapterFrameListener> frameProxy;
    };

    class LayerFrameProxy final : public rtc_adapter::AdapterFrameListener {
    public:
        LayerFrameProxy(InboundVideoTrack* owner, uint32_t ssrc)
            : m_owner(owner), m_ssrc(ssrc) {}
        void onAdapterFrame(const framedag_base::Frame& frame) override
        {
            if (m_owner->shouldForwardSsrc(m_ssrc)) {
                m_owner->onAdapterFrame(frame);
            }
        }
    private:
        InboundVideoTrack* m_owner;
        uint32_t m_ssrc;
    };

    bool shouldForwardSsrc(uint32_t ssrc) const
    {
        std::scoped_lock lock(m_layerMutex);
        return m_activeSsrc == 0 || m_activeSsrc == ssrc;
    }

    rtc_adapter::VideoReceiveAdapter* ensureReceiverForSsrc(uint32_t ssrc, const std::string& rid)
    {
        if (!m_adapter || ssrc == 0) {
            return nullptr;
        }
        std::scoped_lock lock(m_layerMutex);
        auto it = m_layers.find(ssrc);
        if (it != m_layers.end()) {
            if (!rid.empty() && it->second.rid.empty()) {
                it->second.rid = rid;
                if (!m_preferredRid.empty() && rid == m_preferredRid) {
                    m_activeSsrc = ssrc;
                }
            }
            return it->second.receiver;
        }

        Layer layer;
        layer.rid = rid;
        if (layer.rid.empty() && m_layers.size() < m_expectedRids.size()) {
            layer.rid = m_expectedRids[m_layers.size()];
        }
        layer.frameProxy = std::make_unique<LayerFrameProxy>(this, ssrc);

        rtc_adapter::RtcAdapter::Config cfg{};
        cfg.ssrc = ssrc;
        cfg.transport_cc = m_transportCcExtId;
        cfg.frame_listener = layer.frameProxy.get();
        cfg.stats_listener = this;
        cfg.rtp_listener = this;
        layer.receiver = m_adapter->createVideoReceiver(cfg);
        if (m_preferredSpatialId >= 0 || m_preferredTemporalId >= 0) {
            layer.receiver->setPreferredLayers(m_preferredSpatialId, m_preferredTemporalId);
        }

        auto* rawReceiver = layer.receiver;
        const std::string assignedRid = layer.rid;
        m_layers.emplace(ssrc, std::move(layer));
        if (m_activeSsrc == 0 || (!m_preferredRid.empty() && assignedRid == m_preferredRid)) {
            m_activeSsrc = ssrc;
        }
        return rawReceiver;
    }

    void sendPliForSsrc(uint32_t mediaSsrc)
    {
        if (!m_parent || mediaSsrc == 0) {
            return;
        }
        std::array<uint8_t, 12> pli{};
        buildRtcpPli(pli, 1u, mediaSsrc);
        m_parent->sendRawRtcp(pli);
    }

    WebRtcTransport* m_parent;
    std::string m_trackId;
    rtc_adapter::RtcAdapter* m_adapter;
    int m_negotiatedPt;
    int m_internalPt;
    framedag_base::FrameFormat m_format;
    int m_transportCcExtId;
    int m_ridExtId;
    std::vector<std::string> m_expectedRids;

    mutable std::mutex m_layerMutex;
    std::unordered_map<uint32_t, Layer> m_layers;
    std::string m_preferredRid;
    uint32_t m_activeSsrc = 0;
    int m_preferredSpatialId = -1;
    int m_preferredTemporalId = -1;
    std::atomic<bool> m_enabled{true};
};

class WebRtcTransport::InboundAudioTrack final : public framedag_base::FrameSource {
public:
    InboundAudioTrack(framedag_base::FrameFormat format, int negotiatedPt)
        : m_format(format)
        , m_negotiatedPt(negotiatedPt)
    {
    }

    void setEnabled(bool enabled) { m_enabled.store(enabled, std::memory_order_release); }

    void onRtp(const uint8_t* data, size_t len)
    {
        if (!m_enabled.load(std::memory_order_acquire) || !data || len < 12) {
            return;
        }
        const int pt = data[1] & 0x7F;
        if (m_negotiatedPt >= 0 && pt != m_negotiatedPt) {
            return;
        }
        const size_t hdrLen = computeRtpHeaderLength(data, len);
        if (hdrLen >= len) {
            return;
        }
        const uint32_t ts = readU32Be(data + 4);
        framedag_base::Frame f{};
        f.format = m_format;
        f.payload = const_cast<uint8_t*>(data + hdrLen);
        f.length = static_cast<uint32_t>(len - hdrLen);
        f.timeStamp = ts;
        f.additionalInfo.audio.isRtpPacket = 0;
        f.additionalInfo.audio.sampleRate = (m_format == framedag_base::FRAME_FORMAT_OPUS) ? 48000 : 8000;
        f.additionalInfo.audio.channels = (m_format == framedag_base::FRAME_FORMAT_OPUS) ? 2 : 1;
        deliverFrame(f);
    }

private:
    framedag_base::FrameFormat m_format;
    int m_negotiatedPt;
    std::atomic<bool> m_enabled{true};
};

class WebRtcTransport::OutboundVideoTrack final : public framedag_base::FrameDestination,
                                                   public rtc_adapter::AdapterDataListener,
                                                   public rtc_adapter::AdapterFeedbackListener {
public:
    OutboundVideoTrack(WebRtcTransport* parent,
                       rtc_adapter::RtcAdapter* adapter,
                       const std::string& mid,
                       int midExtId,
                       int transportCcExtId,
                       int negotiatedPt,
                       framedag_base::FrameFormat format)
        : m_parent(parent)
        , m_adapter(adapter)
        , m_negotiatedPt(negotiatedPt)
        , m_internalPt(formatToInternalPt(format))
    {
        rtc_adapter::RtcAdapter::Config cfg{};
        cfg.transport_cc = transportCcExtId;
        cfg.mid_ext = midExtId;
        copyCString(cfg.mid, mid);
        cfg.bandwidth_estimation = false;
        cfg.rtp_listener = this;
        cfg.feedback_listener = this;
        m_sender = m_adapter->createVideoSender(cfg);
    }

    ~OutboundVideoTrack() override
    {
        if (m_adapter && m_sender) {
            m_adapter->destroyVideoSender(m_sender);
            m_sender = nullptr;
        }
    }

    uint32_t ssrc() const { return m_sender ? m_sender->ssrc() : 0; }
    void setEnabled(bool enabled) { m_enabled.store(enabled, std::memory_order_release); }

    void onFrame(const framedag_base::Frame& frame) override
    {
        if (!m_enabled.load(std::memory_order_acquire) || !m_sender) {
            return;
        }
        m_sender->onFrame(frame);
    }

    void onRtcp(const uint8_t* data, size_t len)
    {
        if (m_sender && data && len > 0) {
            m_sender->onRtcpData(reinterpret_cast<const char*>(data), static_cast<int>(len));
        }
    }

    void onAdapterData(char* data, int len) override
    {
        if (!m_parent || !data || len <= 0) {
            return;
        }
        auto* bytes = reinterpret_cast<const uint8_t*>(data);
        const std::span<const uint8_t> span(bytes, static_cast<size_t>(len));
        if (isRtcpPacketBytes(bytes, span.size())) {
            m_parent->sendRawRtcp(span);
        } else {
            m_parent->sendRawRtp(span, m_internalPt, m_negotiatedPt);
        }
    }

    void onFeedback(const framedag_base::FeedbackMsg& msg) override
    {
        deliverFeedbackMsg(msg);
    }

private:
    WebRtcTransport* m_parent;
    rtc_adapter::RtcAdapter* m_adapter;
    rtc_adapter::VideoSendAdapter* m_sender = nullptr;
    int m_negotiatedPt;
    int m_internalPt;
    std::atomic<bool> m_enabled{true};
};

class WebRtcTransport::OutboundAudioTrack final : public framedag_base::FrameDestination,
                                                   public rtc_adapter::AdapterDataListener {
public:
    OutboundAudioTrack(WebRtcTransport* parent,
                       rtc_adapter::RtcAdapter* adapter,
                       const std::string& mid,
                       int midExtId,
                       int negotiatedPt,
                       framedag_base::FrameFormat format)
        : m_parent(parent)
        , m_adapter(adapter)
        , m_negotiatedPt(negotiatedPt)
        , m_internalPt(formatToInternalPt(format))
    {
        rtc_adapter::RtcAdapter::Config cfg{};
        cfg.mid_ext = midExtId;
        copyCString(cfg.mid, mid);
        cfg.rtp_listener = this;
        m_sender = m_adapter->createAudioSender(cfg);
    }

    ~OutboundAudioTrack() override
    {
        if (m_adapter && m_sender) {
            m_adapter->destroyAudioSender(m_sender);
            m_sender = nullptr;
        }
    }

    uint32_t ssrc() const { return m_sender ? m_sender->ssrc() : 0; }
    void setEnabled(bool enabled) { m_enabled.store(enabled, std::memory_order_release); }

    void onFrame(const framedag_base::Frame& frame) override
    {
        if (!m_enabled.load(std::memory_order_acquire) || !m_sender) {
            return;
        }
        m_sender->onFrame(frame);
    }

    void onRtcp(const uint8_t* data, size_t len)
    {
        if (m_sender && data && len > 0) {
            m_sender->onRtcpData(reinterpret_cast<const char*>(data), static_cast<int>(len));
        }
    }

    void onAdapterData(char* data, int len) override
    {
        if (!m_parent || !data || len <= 0) {
            return;
        }
        auto* bytes = reinterpret_cast<const uint8_t*>(data);
        const std::span<const uint8_t> span(bytes, static_cast<size_t>(len));
        if (isRtcpPacketBytes(bytes, span.size())) {
            m_parent->sendRawRtcp(span);
        } else {
            m_parent->sendRawRtp(span, m_internalPt, m_negotiatedPt);
        }
    }

private:
    WebRtcTransport* m_parent;
    rtc_adapter::RtcAdapter* m_adapter;
    rtc_adapter::AudioSendAdapter* m_sender = nullptr;
    int m_negotiatedPt;
    int m_internalPt;
    std::atomic<bool> m_enabled{true};
};

// ============================================================================
// WebRtcTransport
// ============================================================================

framedag_base::FrameFormat WebRtcTransport::codecNameToFormat(const std::string& name)
{
    const std::string u = upperCopy(name);
    if (u == "VP8") return framedag_base::FRAME_FORMAT_VP8;
    if (u == "VP9") return framedag_base::FRAME_FORMAT_VP9;
    if (u == "H264") return framedag_base::FRAME_FORMAT_H264;
    if (u == "H265" || u == "HEVC") return framedag_base::FRAME_FORMAT_H265;
    if (u == "AV1" || u == "AV1X") return framedag_base::FRAME_FORMAT_AV1;
    if (u == "OPUS") return framedag_base::FRAME_FORMAT_OPUS;
    if (u == "PCMU") return framedag_base::FRAME_FORMAT_PCMU;
    if (u == "PCMA") return framedag_base::FRAME_FORMAT_PCMA;
    return framedag_base::FRAME_FORMAT_UNKNOWN;
}

int WebRtcTransport::formatToInternalPt(framedag_base::FrameFormat format)
{
    switch (format) {
        case framedag_base::FRAME_FORMAT_VP8: return VP8_90000_PT;
        case framedag_base::FRAME_FORMAT_VP9: return VP9_90000_PT;
        case framedag_base::FRAME_FORMAT_H264: return H264_90000_PT;
        case framedag_base::FRAME_FORMAT_H265: return H265_90000_PT;
        case framedag_base::FRAME_FORMAT_AV1: return AV1_90000_PT;
        case framedag_base::FRAME_FORMAT_OPUS: return OPUS_48000_PT;
        case framedag_base::FRAME_FORMAT_PCMU: return PCMU_8000_PT;
        case framedag_base::FRAME_FORMAT_PCMA: return PCMA_8000_PT;
        default: return -1;
    }
}

WebRtcTransport::WebRtcTransport(Config config, Callbacks callbacks)
    : m_config(std::move(config))
    , m_callbacks(std::move(callbacks))
    , m_cert(m_config.cert ? m_config.cert : DtlsCertificate::sharedDefault())
    , m_rtcAdapter(rtc_adapter::RtcAdapterFactory::CreateUnique())
{
    DtlsSrtpTransport::Callbacks dtlsCbs;
    dtlsCbs.sendPacket = [this](std::span<const uint8_t> data) {
        if (m_ice) {
            m_ice->sendPacket(data);
        }
    };
    dtlsCbs.onReady = [this]() {
        if (m_callbacks.onTransportReady) {
            m_callbacks.onTransportReady();
        }
    };
    dtlsCbs.onFailed = [this](const std::string& reason) {
        if (m_callbacks.onTransportFailed) {
            m_callbacks.onTransportFailed(reason);
        }
    };
    dtlsCbs.onRtp = [this](std::span<const uint8_t> data) {
        onDecryptedRtp(data);
    };
    dtlsCbs.onRtcp = [this](std::span<const uint8_t> data) {
        onDecryptedRtcp(data);
    };

    m_dtls = std::make_unique<DtlsSrtpTransport>(DtlsSrtpTransport::Role::Server, m_cert, std::move(dtlsCbs));
}

WebRtcTransport::~WebRtcTransport()
{
    close();
}

bool WebRtcTransport::ensureIceStarted(bool controlling)
{
    if (m_ice) {
        return true;
    }
    IceTransport::Config iceCfg;
    iceCfg.controlling = controlling;
    iceCfg.minPort = m_config.minPort;
    iceCfg.maxPort = m_config.maxPort;
    iceCfg.stunServer = m_config.stunServer;
    iceCfg.stunPort = m_config.stunPort;
    iceCfg.turnServer = m_config.turnServer;
    iceCfg.turnPort = m_config.turnPort;
    iceCfg.turnUsername = m_config.turnUsername;
    iceCfg.turnPassword = m_config.turnPassword;
    iceCfg.turnTransport = m_config.turnTransport;
    iceCfg.includeLoopback = m_config.includeLoopback;

    IceTransport::Callbacks iceCbs;
    iceCbs.onLocalCandidate = [this](const std::string& cand) {
        {
            std::scoped_lock lock(m_mutex);
            if (std::ranges::find(m_localCandidates, cand) == m_localCandidates.end()) {
                m_localCandidates.push_back(cand);
            }
        }
        m_gatherCv.notify_all();
        if (m_callbacks.onLocalCandidate) {
            m_callbacks.onLocalCandidate(cand);
        }
    };
    iceCbs.onGatheringDone = [this]() {
        {
            std::scoped_lock lock(m_mutex);
            m_gatheringDone = true;
        }
        m_gatherCv.notify_all();
    };
    iceCbs.onStateChanged = [this](IceState state) {
        onIceStateChanged(state);
    };
    iceCbs.onDataReceived = [this](std::span<const uint8_t> data) {
        if (m_dtls) {
            m_dtls->onIncomingPacket(data);
        }
    };

    m_ice = std::make_unique<IceTransport>(std::move(iceCfg), std::move(iceCbs));
    return m_ice->start();
}

void WebRtcTransport::onIceStateChanged(IceState state)
{
    bool shouldStartDtls = false;
    bool failed = false;
    {
        std::scoped_lock lock(m_mutex);
        if (m_closed) {
            return;
        }
        if (state == IceState::Connected || state == IceState::Ready) {
            m_iceConnected = true;
            if (m_remoteDescSet && !m_dtlsStarted) {
                m_dtlsStarted = true;
                shouldStartDtls = true;
            }
        } else if (state == IceState::Failed) {
            failed = true;
        }
    }
    if (shouldStartDtls && m_dtls) {
        m_dtls->startHandshake();
    } else if (failed && m_callbacks.onTransportFailed) {
        m_callbacks.onTransportFailed("ICE connection failed");
    }
}

void WebRtcTransport::maybeStartDtls()
{
    bool shouldStart = false;
    {
        std::scoped_lock lock(m_mutex);
        if (!m_closed && m_iceConnected && m_remoteDescSet && !m_dtlsStarted) {
            m_dtlsStarted = true;
            shouldStart = true;
        }
    }
    if (shouldStart && m_dtls) {
        m_dtls->startHandshake();
    }
}

std::string WebRtcTransport::createOffer(const std::vector<LocalTrackOffer>& tracks)
{
    if (!ensureIceStarted(/*controlling=*/true)) {
        return {};
    }

    std::vector<LocalTrackOffer> prepared = tracks;
    std::vector<TrackInfo> addedInfos;

    {
        std::scoped_lock lock(m_mutex);
        for (size_t i = 0; i < prepared.size(); ++i) {
            auto& t = prepared[i];
            if (t.mid.empty()) {
                t.mid = std::to_string(i);
            }
            if (t.direction == MediaDirection::SendOnly || t.direction == MediaDirection::SendRecv) {
                // Determine primary offered codec so OutboundVideoTrack/AudioTrack PT matches SDP.
                std::string primaryCodec = (t.kind == MediaKind::Video) ? "VP8" : "OPUS";
                if (!t.preferredCodecs.empty()) {
                    primaryCodec = upperCopy(t.preferredCodecs.front());
                }
                framedag_base::FrameFormat primaryFormat = codecNameToFormat(primaryCodec);
                if (primaryFormat == framedag_base::FRAME_FORMAT_UNKNOWN) {
                    primaryFormat = (t.kind == MediaKind::Video)
                        ? framedag_base::FRAME_FORMAT_VP8
                        : framedag_base::FRAME_FORMAT_OPUS;
                }
                int defaultPt = (t.kind == MediaKind::Video) ? 96 : 111;
                if (primaryFormat == framedag_base::FRAME_FORMAT_VP9) defaultPt = 98;
                else if (primaryFormat == framedag_base::FRAME_FORMAT_H264) defaultPt = 102;
                else if (primaryFormat == framedag_base::FRAME_FORMAT_H265) defaultPt = 121;
                else if (primaryFormat == framedag_base::FRAME_FORMAT_AV1) defaultPt = 35;
                else if (primaryFormat == framedag_base::FRAME_FORMAT_PCMU) defaultPt = 0;
                else if (primaryFormat == framedag_base::FRAME_FORMAT_PCMA) defaultPt = 8;

                if (t.kind == MediaKind::Video) {
                    auto out = std::make_unique<OutboundVideoTrack>(
                        this, m_rtcAdapter.get(), t.mid, 1, 3, defaultPt, primaryFormat);
                    t.ssrc = out->ssrc();
                    m_outboundVideo.emplace(t.mid, std::move(out));
                } else {
                    auto out = std::make_unique<OutboundAudioTrack>(
                        this, m_rtcAdapter.get(), t.mid, 1, defaultPt, primaryFormat);
                    t.ssrc = out->ssrc();
                    m_outboundAudio.emplace(t.mid, std::move(out));
                }
            }
        }
    }

    LocalSdpParams params;
    params.iceUfrag = m_ice->getLocalUfrag();
    params.icePwd = m_ice->getLocalPwd();
    params.fingerprint = m_cert->fingerprintSha256();
    params.offerTracks = prepared;

    auto generated = SdpEngine::generateOffer(params);
    {
        std::scoped_lock lock(m_mutex);
        for (const auto& nt : generated.tracks) {
            TrackInfo info;
            info.trackId = nt.mid;
            info.mid = nt.mid;
            info.kind = nt.kind;
            info.localDirection = nt.localDirection;
            info.codecName = nt.codecName;
            info.format = codecNameToFormat(nt.codecName);
            info.localSsrc = nt.localSsrc;
            info.negotiatedPt = nt.negotiatedPayloadType;
            info.rids = nt.rids;
            m_trackInfos[info.trackId] = info;
            addedInfos.push_back(info);
        }
    }

    if (m_callbacks.onLocalDescription) {
        m_callbacks.onLocalDescription("offer", generated.offerSdp);
    }
    for (const auto& info : addedInfos) {
        if (m_callbacks.onTrackAdded) {
            m_callbacks.onTrackAdded(info);
        }
    }
    if (m_callbacks.onTracksCompleted) {
        m_callbacks.onTracksCompleted("offer");
    }
    return generated.offerSdp;
}

bool WebRtcTransport::processSignalingAnswer(const std::string& answerSdp)
{
    auto parsed = SdpEngine::parse(answerSdp);
    if (!parsed) {
        ELOG_ERROR("Failed to parse remote SDP answer");
        return false;
    }

    if (!m_ice) {
        ELOG_ERROR("ICE not started before processing answer");
        return false;
    }

    m_ice->setRemoteCredentials(parsed->iceUfrag, parsed->icePwd);
    m_dtls->setRemoteFingerprint(parsed->fingerprint);
    if (parsed->setup == "passive" || parsed->setup == "actpass") {
        m_dtls->setRole(DtlsSrtpTransport::Role::Client);
    } else {
        m_dtls->setRole(DtlsSrtpTransport::Role::Server);
    }

    std::vector<TrackInfo> addedInbound;
    {
        std::scoped_lock lock(m_mutex);
        for (const auto& rm : parsed->media) {
            if (rm.direction == MediaDirection::SendOnly || rm.direction == MediaDirection::SendRecv) {
                if (rm.codecs.empty()) {
                    continue;
                }
                const auto& codec = rm.codecs.front();
                const auto format = codecNameToFormat(codec.name);
                if (format == framedag_base::FRAME_FORMAT_UNKNOWN) {
                    continue;
                }
                const uint32_t remoteSsrc = rm.ssrcs.empty() ? 0u : rm.ssrcs.front().ssrc;
                const std::string tid = rm.mid;
                int tccExtId = 3;
                int ridExtId = 0;
                for (const auto& ext : rm.extmaps) {
                    if (ext.uri == "http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01") {
                        tccExtId = ext.id;
                    } else if (ext.uri == "urn:ietf:params:rtp-hdrext:sdes:rtp-stream-id") {
                        ridExtId = ext.id;
                    }
                }
                if (rm.kind == MediaKind::Video && !m_inboundVideo.contains(tid)) {
                    auto in = std::make_unique<InboundVideoTrack>(
                        this, tid, m_rtcAdapter.get(), remoteSsrc, codec.payloadType,
                        format, tccExtId, ridExtId, rm.rids);
                    if (remoteSsrc != 0) {
                        m_videoBySsrc[remoteSsrc] = in.get();
                    }
                    m_videoByPt[codec.payloadType] = in.get();
                    m_inboundVideo.emplace(tid, std::move(in));
                } else if (rm.kind == MediaKind::Audio && !m_inboundAudio.contains(tid)) {
                    auto in = std::make_unique<InboundAudioTrack>(format, codec.payloadType);
                    if (remoteSsrc != 0) {
                        m_audioBySsrc[remoteSsrc] = in.get();
                    }
                    m_audioByPt[codec.payloadType] = in.get();
                    m_inboundAudio.emplace(tid, std::move(in));
                }
            }
        }
        m_remoteDescSet = true;
    }

    for (const auto& cand : parsed->candidates) {
        m_ice->addRemoteCandidate(cand);
    }
    for (const auto& rm : parsed->media) {
        for (const auto& cand : rm.candidates) {
            m_ice->addRemoteCandidate(cand);
        }
    }

    (void)addedInbound;
    maybeStartDtls();
    return true;
}

bool WebRtcTransport::processSignalingOffer(const std::string& offerSdp, std::string* outAnswerSdp)
{
    auto parsed = SdpEngine::parse(offerSdp);
    if (!parsed) {
        ELOG_ERROR("Failed to parse remote SDP offer");
        return false;
    }

    if (!ensureIceStarted(/*controlling=*/false)) {
        return false;
    }

    // Wait briefly for host/local ICE candidates so non-trickle HTTP clients
    // (WHEP/WHIP) receive a directly usable answer SDP.
    std::vector<std::string> localCandidates;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_gatherCv.wait_for(lock, std::chrono::milliseconds(500),
                            [this] { return m_gatheringDone; });
        localCandidates = m_localCandidates;
    }

    // Negotiate answer first using SdpEngine so outbound tracks use the exact negotiated codec/PT.
    LocalSdpParams previewParams;
    previewParams.iceUfrag = m_ice->getLocalUfrag();
    previewParams.icePwd = m_ice->getLocalPwd();
    previewParams.fingerprint = m_cert->fingerprintSha256();
    previewParams.iceCandidates = localCandidates;
    auto preview = SdpEngine::negotiateAnswer(*parsed, previewParams);

    std::vector<uint32_t> videoSsrcs;
    std::vector<uint32_t> audioSsrcs;
    std::unordered_map<std::string, std::unique_ptr<OutboundVideoTrack>> newOutVideo;
    std::unordered_map<std::string, std::unique_ptr<OutboundAudioTrack>> newOutAudio;

    for (const auto& nt : preview.tracks) {
        if (nt.localDirection != MediaDirection::SendOnly &&
            nt.localDirection != MediaDirection::SendRecv) {
            continue;
        }
        if (nt.negotiatedPayloadType < 0) {
            continue;
        }
        const auto format = codecNameToFormat(nt.codecName);
        if (format == framedag_base::FRAME_FORMAT_UNKNOWN) {
            continue;
        }
        if (nt.kind == MediaKind::Video) {
            auto out = std::make_unique<OutboundVideoTrack>(
                this, m_rtcAdapter.get(), nt.mid, nt.midExtId, nt.transportCcExtId,
                nt.negotiatedPayloadType, format);
            videoSsrcs.push_back(out->ssrc());
            newOutVideo.emplace(nt.mid, std::move(out));
        } else {
            auto out = std::make_unique<OutboundAudioTrack>(
                this, m_rtcAdapter.get(), nt.mid, nt.midExtId,
                nt.negotiatedPayloadType, format);
            audioSsrcs.push_back(out->ssrc());
            newOutAudio.emplace(nt.mid, std::move(out));
        }
    }

    LocalSdpParams params = previewParams;
    params.videoSsrcsToAssign = std::move(videoSsrcs);
    params.audioSsrcsToAssign = std::move(audioSsrcs);

    auto negotiated = SdpEngine::negotiateAnswer(*parsed, params);

    m_ice->setRemoteCredentials(parsed->iceUfrag, parsed->icePwd);
    m_dtls->setRemoteFingerprint(parsed->fingerprint);
    if (negotiated.answer.setup == "active") {
        m_dtls->setRole(DtlsSrtpTransport::Role::Client);
    } else {
        m_dtls->setRole(DtlsSrtpTransport::Role::Server);
    }

    {
        std::scoped_lock lock(m_mutex);
        for (auto& [mid, track] : newOutVideo) {
            m_outboundVideo.emplace(mid, std::move(track));
        }
        for (auto& [mid, track] : newOutAudio) {
            m_outboundAudio.emplace(mid, std::move(track));
        }
    }

    registerTracks(negotiated.tracks, "offer");

    {
        std::scoped_lock lock(m_mutex);
        m_remoteDescSet = true;
    }

    for (const auto& cand : parsed->candidates) {
        m_ice->addRemoteCandidate(cand);
    }
    for (const auto& rm : parsed->media) {
        for (const auto& cand : rm.candidates) {
            m_ice->addRemoteCandidate(cand);
        }
    }

    if (outAnswerSdp) {
        *outAnswerSdp = negotiated.answerSdp;
    }
    if (m_callbacks.onLocalDescription) {
        m_callbacks.onLocalDescription("answer", negotiated.answerSdp);
    }

    maybeStartDtls();
    return true;
}

void WebRtcTransport::registerTracks(const std::vector<NegotiatedTrack>& tracks,
                                     const std::string& operationId)
{
    std::vector<TrackInfo> added;
    {
        std::scoped_lock lock(m_mutex);
        for (const auto& nt : tracks) {
            if (nt.localDirection == MediaDirection::Inactive) {
                continue;
            }
            const auto format = codecNameToFormat(nt.codecName);
            TrackInfo info;
            info.trackId = nt.mid;
            info.mid = nt.mid;
            info.kind = nt.kind;
            info.localDirection = nt.localDirection;
            info.codecName = nt.codecName;
            info.format = format;
            info.remoteSsrc = nt.remoteSsrc;
            info.localSsrc = nt.localSsrc;
            info.negotiatedPt = nt.negotiatedPayloadType;
            info.rids = nt.rids;
            m_trackInfos[info.trackId] = info;
            added.push_back(info);

            if (nt.localDirection == MediaDirection::RecvOnly ||
                nt.localDirection == MediaDirection::SendRecv) {
                if (nt.kind == MediaKind::Video && !m_inboundVideo.contains(info.trackId)) {
                    auto in = std::make_unique<InboundVideoTrack>(
                        this, info.trackId, m_rtcAdapter.get(), nt.remoteSsrc,
                        nt.negotiatedPayloadType, format, nt.transportCcExtId,
                        nt.ridExtId, nt.rids);
                    if (nt.remoteSsrc != 0) {
                        m_videoBySsrc[nt.remoteSsrc] = in.get();
                    }
                    if (nt.negotiatedPayloadType >= 0) {
                        m_videoByPt[nt.negotiatedPayloadType] = in.get();
                    }
                    m_inboundVideo.emplace(info.trackId, std::move(in));
                } else if (nt.kind == MediaKind::Audio && !m_inboundAudio.contains(info.trackId)) {
                    auto in = std::make_unique<InboundAudioTrack>(format, nt.negotiatedPayloadType);
                    if (nt.remoteSsrc != 0) {
                        m_audioBySsrc[nt.remoteSsrc] = in.get();
                    }
                    if (nt.negotiatedPayloadType >= 0) {
                        m_audioByPt[nt.negotiatedPayloadType] = in.get();
                    }
                    m_inboundAudio.emplace(info.trackId, std::move(in));
                }
            }
        }
    }

    for (const auto& info : added) {
        if (m_callbacks.onTrackAdded) {
            m_callbacks.onTrackAdded(info);
        }
    }
    if (m_callbacks.onTracksCompleted) {
        m_callbacks.onTracksCompleted(operationId);
    }
}

bool WebRtcTransport::addRemoteCandidate(const std::string& candidateLine)
{
    if (!m_ice) {
        return false;
    }
    return m_ice->addRemoteCandidate(candidateLine);
}

void WebRtcTransport::onDecryptedRtp(std::span<const uint8_t> data)
{
    if (data.size() < 12) {
        return;
    }
    const uint8_t* raw = data.data();
    const size_t len = data.size();
    const uint32_t ssrc = readU32Be(raw + 8);
    const int pt = raw[1] & 0x7F;
    InboundVideoTrack* vTrack = nullptr;
    InboundAudioTrack* aTrack = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        if (auto it = m_videoBySsrc.find(ssrc); it != m_videoBySsrc.end()) {
            vTrack = it->second;
        } else if (auto ait = m_audioBySsrc.find(ssrc); ait != m_audioBySsrc.end()) {
            aTrack = ait->second;
        } else if (auto vpt = m_videoByPt.find(pt); vpt != m_videoByPt.end()) {
            // Dynamic SSRC binding (supports offers omitting a=ssrc: and Simulcast multi-SSRC).
            vTrack = vpt->second;
            m_videoBySsrc[ssrc] = vTrack;
        } else if (auto apt = m_audioByPt.find(pt); apt != m_audioByPt.end()) {
            aTrack = apt->second;
            m_audioBySsrc[ssrc] = aTrack;
        }
    }
    if (vTrack) {
        vTrack->onRtp(raw, len);
    } else if (aTrack) {
        aTrack->onRtp(raw, len);
    }
}

void WebRtcTransport::onDecryptedRtcp(std::span<const uint8_t> data)
{
    if (data.size() < 8) {
        return;
    }
    const uint8_t* raw = data.data();
    const size_t len = data.size();
    std::scoped_lock lock(m_mutex);
    for (auto& [mid, track] : m_outboundVideo) {
        (void)mid;
        track->onRtcp(raw, len);
    }
    for (auto& [mid, track] : m_outboundAudio) {
        (void)mid;
        track->onRtcp(raw, len);
    }
}

void WebRtcTransport::sendRawRtp(std::span<const uint8_t> data, int internalPt, int negotiatedPt)
{
    if (!m_dtls || data.empty()) {
        return;
    }
    if (internalPt >= 0 && negotiatedPt >= 0 && internalPt != negotiatedPt) {
        std::vector<uint8_t> buf(data.begin(), data.end());
        remapRtpPayloadType(buf.data(), buf.size(), internalPt, negotiatedPt);
        m_dtls->protectAndSendRtp(buf);
    } else {
        m_dtls->protectAndSendRtp(data);
    }
}

void WebRtcTransport::sendRawRtcp(std::span<const uint8_t> data)
{
    if (m_dtls && !data.empty()) {
        m_dtls->protectAndSendRtcp(data);
    }
}

framedag_base::FrameSource* WebRtcTransport::getInboundTrackSource(const std::string& trackId)
{
    std::scoped_lock lock(m_mutex);
    if (auto it = m_inboundVideo.find(trackId); it != m_inboundVideo.end()) {
        return it->second.get();
    }
    if (auto it = m_inboundAudio.find(trackId); it != m_inboundAudio.end()) {
        return it->second.get();
    }
    return nullptr;
}

framedag_base::FrameDestination* WebRtcTransport::getOutboundTrackDest(const std::string& trackId)
{
    std::scoped_lock lock(m_mutex);
    if (auto it = m_outboundVideo.find(trackId); it != m_outboundVideo.end()) {
        return it->second.get();
    }
    if (auto it = m_outboundAudio.find(trackId); it != m_outboundAudio.end()) {
        return it->second.get();
    }
    return nullptr;
}

bool WebRtcTransport::setTrackEnabled(const std::string& trackId, bool enabled)
{
    std::scoped_lock lock(m_mutex);
    if (auto it = m_inboundVideo.find(trackId); it != m_inboundVideo.end()) {
        it->second->setEnabled(enabled);
        return true;
    }
    if (auto it = m_inboundAudio.find(trackId); it != m_inboundAudio.end()) {
        it->second->setEnabled(enabled);
        return true;
    }
    if (auto it = m_outboundVideo.find(trackId); it != m_outboundVideo.end()) {
        it->second->setEnabled(enabled);
        return true;
    }
    if (auto it = m_outboundAudio.find(trackId); it != m_outboundAudio.end()) {
        it->second->setEnabled(enabled);
        return true;
    }
    return false;
}

bool WebRtcTransport::setPreferredSimulcastRid(const std::string& trackId, const std::string& rid)
{
    std::scoped_lock lock(m_mutex);
    if (auto it = m_inboundVideo.find(trackId); it != m_inboundVideo.end()) {
        it->second->setPreferredRid(rid);
        return true;
    }
    return false;
}

bool WebRtcTransport::setPreferredSvcLayers(const std::string& trackId, int spatialId, int temporalId)
{
    std::scoped_lock lock(m_mutex);
    if (auto it = m_inboundVideo.find(trackId); it != m_inboundVideo.end()) {
        it->second->setPreferredLayers(spatialId, temporalId);
        return true;
    }
    return false;
}

std::vector<TrackInfo> WebRtcTransport::getTracks() const
{
    std::scoped_lock lock(m_mutex);
    std::vector<TrackInfo> out;
    out.reserve(m_trackInfos.size());
    for (const auto& [id, info] : m_trackInfos) {
        (void)id;
        out.push_back(info);
    }
    return out;
}

void WebRtcTransport::close()
{
    {
        std::scoped_lock lock(m_mutex);
        if (m_closed) {
            return;
        }
        m_closed = true;
    }
    // Stop network I/O before tearing down DTLS and media tracks.
    if (m_ice) {
        m_ice->close();
    }
    if (m_dtls) {
        m_dtls->close();
    }
    {
        std::scoped_lock lock(m_mutex);
        m_videoBySsrc.clear();
        m_audioBySsrc.clear();
        m_videoByPt.clear();
        m_audioByPt.clear();
        m_inboundVideo.clear();
        m_inboundAudio.clear();
        m_outboundVideo.clear();
        m_outboundAudio.clear();
    }
    m_dtls.reset();
    m_ice.reset();
    m_rtcAdapter.reset();
}

} // namespace framedag_webrtc

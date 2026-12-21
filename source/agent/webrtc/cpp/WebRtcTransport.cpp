// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "WebRtcTransport.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

#include <SsrcGenerator.h>
#include <rtputils.h>

namespace owt_webrtc {

DEFINE_LOGGER(WebRtcTransport, "owt.WebRtcTransport");

namespace {

uint32_t readU32Be(const uint8_t* p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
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

std::string upperCopy(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

} // namespace

// ============================================================================
// Track Bridge Implementations
// ============================================================================

class WebRtcTransport::InboundVideoTrack final : public owt_base::FrameSource,
                                                  public rtc_adapter::AdapterFrameListener,
                                                  public rtc_adapter::AdapterStatsListener,
                                                  public rtc_adapter::AdapterDataListener {
public:
    InboundVideoTrack(WebRtcTransport* parent,
                      std::string trackId,
                      rtc_adapter::RtcAdapter* adapter,
                      uint32_t ssrc,
                      int negotiatedPt,
                      owt_base::FrameFormat format,
                      int transportCcExtId)
        : m_parent(parent)
        , m_trackId(std::move(trackId))
        , m_adapter(adapter)
        , m_negotiatedPt(negotiatedPt)
        , m_internalPt(formatToInternalPt(format))
        , m_format(format)
    {
        rtc_adapter::RtcAdapter::Config cfg{};
        cfg.ssrc = ssrc;
        cfg.transport_cc = transportCcExtId;
        cfg.frame_listener = this;
        cfg.stats_listener = this;
        cfg.rtp_listener = this;
        m_receiver = m_adapter->createVideoReceiver(cfg);
    }

    ~InboundVideoTrack() override
    {
        if (m_adapter && m_receiver) {
            m_adapter->destoryVideoReceiver(m_receiver);
            m_receiver = nullptr;
        }
    }

    void setEnabled(bool enabled) { m_enabled.store(enabled, std::memory_order_release); }

    void onRtp(const uint8_t* data, size_t len)
    {
        if (!m_enabled.load(std::memory_order_acquire) || !m_receiver) {
            return;
        }
        std::vector<uint8_t> buf(data, data + len);
        remapRtpPayloadType(buf.data(), buf.size(), m_negotiatedPt, m_internalPt);
        m_receiver->onRtpData(reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()));
    }

    void onFeedback(const owt_base::FeedbackMsg& msg) override
    {
        if (msg.type == owt_base::VIDEO_FEEDBACK &&
            msg.cmd == owt_base::REQUEST_KEY_FRAME && m_receiver) {
            m_receiver->requestKeyFrame();
        }
    }

    void onAdapterFrame(const owt_base::Frame& frame) override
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
                m_trackId, stat.width, stat.height, owt_base::getFormatStr(stat.format));
        }
    }

    void onAdapterData(char* data, int len) override
    {
        if (m_parent && data && len > 0) {
            m_parent->sendRawRtcp(reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(len));
        }
    }

private:
    WebRtcTransport* m_parent;
    std::string m_trackId;
    rtc_adapter::RtcAdapter* m_adapter;
    rtc_adapter::VideoReceiveAdapter* m_receiver = nullptr;
    int m_negotiatedPt;
    int m_internalPt;
    owt_base::FrameFormat m_format;
    std::atomic<bool> m_enabled{true};
};

class WebRtcTransport::InboundAudioTrack final : public owt_base::FrameSource {
public:
    InboundAudioTrack(owt_base::FrameFormat format, int negotiatedPt)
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
        owt_base::Frame f{};
        f.format = m_format;
        f.payload = const_cast<uint8_t*>(data + hdrLen);
        f.length = static_cast<uint32_t>(len - hdrLen);
        f.timeStamp = ts;
        f.additionalInfo.audio.isRtpPacket = 0;
        f.additionalInfo.audio.sampleRate = (m_format == owt_base::FRAME_FORMAT_OPUS) ? 48000 : 8000;
        f.additionalInfo.audio.channels = (m_format == owt_base::FRAME_FORMAT_OPUS) ? 2 : 1;
        deliverFrame(f);
    }

private:
    owt_base::FrameFormat m_format;
    int m_negotiatedPt;
    std::atomic<bool> m_enabled{true};
};

class WebRtcTransport::OutboundVideoTrack final : public owt_base::FrameDestination,
                                                   public rtc_adapter::AdapterDataListener,
                                                   public rtc_adapter::AdapterFeedbackListener {
public:
    OutboundVideoTrack(WebRtcTransport* parent,
                       rtc_adapter::RtcAdapter* adapter,
                       const std::string& mid,
                       int midExtId,
                       int transportCcExtId,
                       int negotiatedPt,
                       owt_base::FrameFormat format)
        : m_parent(parent)
        , m_adapter(adapter)
        , m_negotiatedPt(negotiatedPt)
        , m_internalPt(formatToInternalPt(format))
    {
        rtc_adapter::RtcAdapter::Config cfg{};
        cfg.transport_cc = transportCcExtId;
        cfg.mid_ext = midExtId;
        std::strncpy(cfg.mid, mid.c_str(), sizeof(cfg.mid) - 1);
        cfg.bandwidth_estimation = false;
        cfg.rtp_listener = this;
        cfg.feedback_listener = this;
        m_sender = m_adapter->createVideoSender(cfg);
    }

    ~OutboundVideoTrack() override
    {
        if (m_adapter && m_sender) {
            m_adapter->destoryVideoSender(m_sender);
            m_sender = nullptr;
        }
    }

    uint32_t ssrc() const { return m_sender ? m_sender->ssrc() : 0; }
    void setEnabled(bool enabled) { m_enabled.store(enabled, std::memory_order_release); }

    void onFrame(const owt_base::Frame& frame) override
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
        const size_t sz = static_cast<size_t>(len);
        if (isRtcpPacketBytes(bytes, sz)) {
            m_parent->sendRawRtcp(bytes, sz);
        } else {
            m_parent->sendRawRtp(bytes, sz, m_internalPt, m_negotiatedPt);
        }
    }

    void onFeedback(const owt_base::FeedbackMsg& msg) override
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

class WebRtcTransport::OutboundAudioTrack final : public owt_base::FrameDestination,
                                                   public rtc_adapter::AdapterDataListener {
public:
    OutboundAudioTrack(WebRtcTransport* parent,
                       rtc_adapter::RtcAdapter* adapter,
                       const std::string& mid,
                       int midExtId,
                       int negotiatedPt,
                       owt_base::FrameFormat format)
        : m_parent(parent)
        , m_adapter(adapter)
        , m_negotiatedPt(negotiatedPt)
        , m_internalPt(formatToInternalPt(format))
    {
        rtc_adapter::RtcAdapter::Config cfg{};
        cfg.mid_ext = midExtId;
        std::strncpy(cfg.mid, mid.c_str(), sizeof(cfg.mid) - 1);
        cfg.rtp_listener = this;
        m_sender = m_adapter->createAudioSender(cfg);
    }

    ~OutboundAudioTrack() override
    {
        if (m_adapter && m_sender) {
            m_adapter->destoryAudioSender(m_sender);
            m_sender = nullptr;
        }
    }

    uint32_t ssrc() const { return m_sender ? m_sender->ssrc() : 0; }
    void setEnabled(bool enabled) { m_enabled.store(enabled, std::memory_order_release); }

    void onFrame(const owt_base::Frame& frame) override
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
        const size_t sz = static_cast<size_t>(len);
        if (isRtcpPacketBytes(bytes, sz)) {
            m_parent->sendRawRtcp(bytes, sz);
        } else {
            m_parent->sendRawRtp(bytes, sz, m_internalPt, m_negotiatedPt);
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

owt_base::FrameFormat WebRtcTransport::codecNameToFormat(const std::string& name)
{
    const std::string u = upperCopy(name);
    if (u == "VP8") return owt_base::FRAME_FORMAT_VP8;
    if (u == "VP9") return owt_base::FRAME_FORMAT_VP9;
    if (u == "H264") return owt_base::FRAME_FORMAT_H264;
    if (u == "H265" || u == "HEVC") return owt_base::FRAME_FORMAT_H265;
    if (u == "AV1" || u == "AV1X") return owt_base::FRAME_FORMAT_AV1;
    if (u == "OPUS") return owt_base::FRAME_FORMAT_OPUS;
    if (u == "PCMU") return owt_base::FRAME_FORMAT_PCMU;
    if (u == "PCMA") return owt_base::FRAME_FORMAT_PCMA;
    return owt_base::FRAME_FORMAT_UNKNOWN;
}

int WebRtcTransport::formatToInternalPt(owt_base::FrameFormat format)
{
    switch (format) {
        case owt_base::FRAME_FORMAT_VP8: return VP8_90000_PT;
        case owt_base::FRAME_FORMAT_VP9: return VP9_90000_PT;
        case owt_base::FRAME_FORMAT_H264: return H264_90000_PT;
        case owt_base::FRAME_FORMAT_H265: return H265_90000_PT;
        case owt_base::FRAME_FORMAT_AV1: return AV1_90000_PT;
        case owt_base::FRAME_FORMAT_OPUS: return OPUS_48000_PT;
        case owt_base::FRAME_FORMAT_PCMU: return PCMU_8000_PT;
        case owt_base::FRAME_FORMAT_PCMA: return PCMA_8000_PT;
        default: return -1;
    }
}

WebRtcTransport::WebRtcTransport(Config config, Callbacks callbacks)
    : m_config(std::move(config))
    , m_callbacks(std::move(callbacks))
    , m_cert(m_config.cert ? m_config.cert : DtlsCertificate::sharedDefault())
    , m_rtcAdapter(rtc_adapter::RtcAdapterFactory::CreateRtcAdapter())
{
    DtlsSrtpTransport::Callbacks dtlsCbs;
    dtlsCbs.sendPacket = [this](const uint8_t* data, size_t len) {
        if (m_ice) {
            m_ice->sendPacket(data, len);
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
    dtlsCbs.onRtp = [this](const uint8_t* data, size_t len) {
        onDecryptedRtp(data, len);
    };
    dtlsCbs.onRtcp = [this](const uint8_t* data, size_t len) {
        onDecryptedRtcp(data, len);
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
    iceCfg.includeLoopback = m_config.includeLoopback;

    IceTransport::Callbacks iceCbs;
    iceCbs.onLocalCandidate = [this](const std::string& cand) {
        if (m_callbacks.onLocalCandidate) {
            m_callbacks.onLocalCandidate(cand);
        }
    };
    iceCbs.onStateChanged = [this](IceState state) {
        onIceStateChanged(state);
    };
    iceCbs.onDataReceived = [this](const uint8_t* data, size_t len) {
        if (m_dtls) {
            m_dtls->onIncomingPacket(data, len);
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
        std::lock_guard<std::mutex> lock(m_mutex);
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
        std::lock_guard<std::mutex> lock(m_mutex);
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
        std::lock_guard<std::mutex> lock(m_mutex);
        for (size_t i = 0; i < prepared.size(); ++i) {
            auto& t = prepared[i];
            if (t.mid.empty()) {
                t.mid = std::to_string(i);
            }
            if (t.direction == MediaDirection::SendOnly || t.direction == MediaDirection::SendRecv) {
                if (t.kind == MediaKind::Video) {
                    auto out = std::make_unique<OutboundVideoTrack>(
                        this, m_rtcAdapter, t.mid, 1, 3, 96, owt_base::FRAME_FORMAT_VP8);
                    t.ssrc = out->ssrc();
                    m_outboundVideo.emplace(t.mid, std::move(out));
                } else {
                    auto out = std::make_unique<OutboundAudioTrack>(
                        this, m_rtcAdapter, t.mid, 1, 111, owt_base::FRAME_FORMAT_OPUS);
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
        std::lock_guard<std::mutex> lock(m_mutex);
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
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& rm : parsed->media) {
            if (rm.direction == MediaDirection::SendOnly || rm.direction == MediaDirection::SendRecv) {
                if (rm.codecs.empty() || rm.ssrcs.empty()) {
                    continue;
                }
                const auto& codec = rm.codecs.front();
                const auto format = codecNameToFormat(codec.name);
                const uint32_t remoteSsrc = rm.ssrcs.front().ssrc;
                const std::string tid = rm.mid;
                if (rm.kind == MediaKind::Video && !m_inboundVideo.count(tid)) {
                    auto in = std::make_unique<InboundVideoTrack>(
                        this, tid, m_rtcAdapter, remoteSsrc, codec.payloadType, format, 3);
                    m_videoBySsrc[remoteSsrc] = in.get();
                    m_inboundVideo.emplace(tid, std::move(in));
                } else if (rm.kind == MediaKind::Audio && !m_inboundAudio.count(tid)) {
                    auto in = std::make_unique<InboundAudioTrack>(format, codec.payloadType);
                    m_audioBySsrc[remoteSsrc] = in.get();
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

    // Create outbound senders before negotiating answer so we can emit real SSRCs.
    std::vector<uint32_t> videoSsrcs;
    std::vector<uint32_t> audioSsrcs;
    std::unordered_map<std::string, std::unique_ptr<OutboundVideoTrack>> newOutVideo;
    std::unordered_map<std::string, std::unique_ptr<OutboundAudioTrack>> newOutAudio;

    for (size_t i = 0; i < parsed->media.size(); ++i) {
        const auto& rm = parsed->media[i];
        const auto localDir = SdpEngine::flipDirection(rm.direction);
        if (localDir != MediaDirection::SendOnly && localDir != MediaDirection::SendRecv) {
            continue;
        }
        if (rm.codecs.empty()) {
            continue;
        }
        const std::string mid = rm.mid.empty() ? std::to_string(i) : rm.mid;
        const auto format = codecNameToFormat(rm.codecs.front().name);
        if (format == owt_base::FRAME_FORMAT_UNKNOWN) {
            continue;
        }
        int midExtId = 0;
        int tccExtId = 0;
        for (const auto& ext : rm.extmaps) {
            if (ext.uri == "urn:ietf:params:rtp-hdrext:sdes:mid") midExtId = ext.id;
            if (ext.uri == "http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01") {
                tccExtId = ext.id;
            }
        }
        if (rm.kind == MediaKind::Video) {
            auto out = std::make_unique<OutboundVideoTrack>(
                this, m_rtcAdapter, mid, midExtId, tccExtId, rm.codecs.front().payloadType, format);
            videoSsrcs.push_back(out->ssrc());
            newOutVideo.emplace(mid, std::move(out));
        } else {
            auto out = std::make_unique<OutboundAudioTrack>(
                this, m_rtcAdapter, mid, midExtId, rm.codecs.front().payloadType, format);
            audioSsrcs.push_back(out->ssrc());
            newOutAudio.emplace(mid, std::move(out));
        }
    }

    LocalSdpParams params;
    params.iceUfrag = m_ice->getLocalUfrag();
    params.icePwd = m_ice->getLocalPwd();
    params.fingerprint = m_cert->fingerprintSha256();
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
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& [mid, track] : newOutVideo) {
            m_outboundVideo.emplace(mid, std::move(track));
        }
        for (auto& [mid, track] : newOutAudio) {
            m_outboundAudio.emplace(mid, std::move(track));
        }
    }

    registerTracks(negotiated.tracks, "offer");

    {
        std::lock_guard<std::mutex> lock(m_mutex);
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
        std::lock_guard<std::mutex> lock(m_mutex);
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
            m_trackInfos[info.trackId] = info;
            added.push_back(info);

            if ((nt.localDirection == MediaDirection::RecvOnly ||
                 nt.localDirection == MediaDirection::SendRecv) &&
                nt.remoteSsrc != 0) {
                if (nt.kind == MediaKind::Video && !m_inboundVideo.count(info.trackId)) {
                    auto in = std::make_unique<InboundVideoTrack>(
                        this, info.trackId, m_rtcAdapter, nt.remoteSsrc,
                        nt.negotiatedPayloadType, format, nt.transportCcExtId);
                    m_videoBySsrc[nt.remoteSsrc] = in.get();
                    m_inboundVideo.emplace(info.trackId, std::move(in));
                } else if (nt.kind == MediaKind::Audio && !m_inboundAudio.count(info.trackId)) {
                    auto in = std::make_unique<InboundAudioTrack>(format, nt.negotiatedPayloadType);
                    m_audioBySsrc[nt.remoteSsrc] = in.get();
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

void WebRtcTransport::onDecryptedRtp(const uint8_t* data, size_t len)
{
    if (!data || len < 12) {
        return;
    }
    const uint32_t ssrc = readU32Be(data + 8);
    InboundVideoTrack* vTrack = nullptr;
    InboundAudioTrack* aTrack = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (auto it = m_videoBySsrc.find(ssrc); it != m_videoBySsrc.end()) {
            vTrack = it->second;
        } else if (auto ait = m_audioBySsrc.find(ssrc); ait != m_audioBySsrc.end()) {
            aTrack = ait->second;
        }
    }
    if (vTrack) {
        vTrack->onRtp(data, len);
    } else if (aTrack) {
        aTrack->onRtp(data, len);
    }
}

void WebRtcTransport::onDecryptedRtcp(const uint8_t* data, size_t len)
{
    if (!data || len < 8) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& [mid, track] : m_outboundVideo) {
        (void)mid;
        track->onRtcp(data, len);
    }
    for (auto& [mid, track] : m_outboundAudio) {
        (void)mid;
        track->onRtcp(data, len);
    }
}

void WebRtcTransport::sendRawRtp(const uint8_t* data, size_t len, int internalPt, int negotiatedPt)
{
    if (!m_dtls || !data || len == 0) {
        return;
    }
    if (internalPt >= 0 && negotiatedPt >= 0 && internalPt != negotiatedPt) {
        std::vector<uint8_t> buf(data, data + len);
        remapRtpPayloadType(buf.data(), buf.size(), internalPt, negotiatedPt);
        m_dtls->protectAndSendRtp(buf.data(), buf.size());
    } else {
        m_dtls->protectAndSendRtp(data, len);
    }
}

void WebRtcTransport::sendRawRtcp(const uint8_t* data, size_t len)
{
    if (m_dtls && data && len > 0) {
        m_dtls->protectAndSendRtcp(data, len);
    }
}

owt_base::FrameSource* WebRtcTransport::getInboundTrackSource(const std::string& trackId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (auto it = m_inboundVideo.find(trackId); it != m_inboundVideo.end()) {
        return it->second.get();
    }
    if (auto it = m_inboundAudio.find(trackId); it != m_inboundAudio.end()) {
        return it->second.get();
    }
    return nullptr;
}

owt_base::FrameDestination* WebRtcTransport::getOutboundTrackDest(const std::string& trackId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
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
    std::lock_guard<std::mutex> lock(m_mutex);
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

std::vector<TrackInfo> WebRtcTransport::getTracks() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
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
        std::lock_guard<std::mutex> lock(m_mutex);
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
        std::lock_guard<std::mutex> lock(m_mutex);
        m_videoBySsrc.clear();
        m_audioBySsrc.clear();
        m_inboundVideo.clear();
        m_inboundAudio.clear();
        m_outboundVideo.clear();
        m_outboundAudio.clear();
    }
    m_dtls.reset();
    m_ice.reset();
    if (m_rtcAdapter) {
        rtc_adapter::RtcAdapterFactory::DestroyRtcAdapter(m_rtcAdapter);
        m_rtcAdapter = nullptr;
    }
}

} // namespace owt_webrtc

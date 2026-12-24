// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "SdpEngine.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <map>
#include <optional>
#include <ranges>
#include <string_view>

namespace framedag_webrtc {

namespace {

constexpr const char* kExtTransportCc =
    "http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01";
constexpr const char* kExtMid = "urn:ietf:params:rtp-hdrext:sdes:mid";
constexpr const char* kExtRid = "urn:ietf:params:rtp-hdrext:sdes:rtp-stream-id";
constexpr const char* kExtAbsSendTime =
    "http://www.webrtc.org/experiments/rtp-hdrext/abs-send-time";

std::string toUpper(std::string_view sv)
{
    std::string s(sv);
    std::ranges::transform(s, s.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

template <typename T>
void appendNumber(std::string& out, T value)
{
    std::array<char, 32> buf{};
    const auto [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    if (ec == std::errc{}) {
        out.append(buf.data(), static_cast<size_t>(ptr - buf.data()));
    }
}

std::string trimCr(std::string_view sv)
{
    while (!sv.empty() && (sv.back() == '\r' || sv.back() == '\n' || sv.back() == ' ')) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

std::vector<std::string> split(std::string_view s, char delim)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        const size_t pos = s.find(delim, start);
        const size_t end = (pos == std::string_view::npos) ? s.size() : pos;
        if (end > start) {
            out.emplace_back(s.substr(start, end - start));
        }
        if (pos == std::string_view::npos) {
            break;
        }
        start = pos + 1;
    }
    return out;
}

template <typename T>
std::optional<T> parseNumber(std::string_view text)
{
    if (text.empty()) {
        return std::nullopt;
    }
    T value{};
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

bool isSupportedAudioCodec(std::string_view name)
{
    const std::string u = toUpper(name);
    return u == "OPUS" || u == "PCMU" || u == "PCMA";
}

bool isSupportedVideoCodec(std::string_view name)
{
    const std::string u = toUpper(name);
    return u == "VP8" || u == "VP9" || u == "H264" || u == "H265" || u == "HEVC" || u == "AV1";
}

SdpCodec makeDefaultVideoCodec(std::string_view name)
{
    const std::string u = toUpper(name);
    const std::vector<std::string> fb = {"nack", "nack pli", "ccm fir", "goog-remb", "transport-cc"};
    if (u == "VP8") {
        return SdpCodec{96, "VP8", 90000, 0, "", fb};
    }
    if (u == "VP9") {
        return SdpCodec{98, "VP9", 90000, 0, "profile-id=0", fb};
    }
    if (u == "H264") {
        return SdpCodec{102, "H264", 90000, 0,
                        "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f", fb};
    }
    if (u == "H265" || u == "HEVC") {
        return SdpCodec{121, "H265", 90000, 0, "", fb};
    }
    if (u == "AV1") {
        return SdpCodec{35, "AV1", 90000, 0, "level-idx=5;profile=0;tier=0", fb};
    }
    return SdpCodec{};
}

int findExtId(const std::vector<SdpExtmap>& extmaps, const char* uri)
{
    for (const auto& ext : extmaps) {
        if (ext.uri == uri) {
            return ext.id;
        }
    }
    return 0;
}

std::string negotiateSetup(const std::string& remoteSetup)
{
    if (remoteSetup == "active") {
        return "passive";
    }
    if (remoteSetup == "passive") {
        return "active";
    }
    // RFC 5763: answerer prefers passive when offerer sends actpass.
    return "passive";
}

SdpCodec* findCodecByPt(SdpMediaSection& media, int pt)
{
    for (auto& c : media.codecs) {
        if (c.payloadType == pt) {
            return &c;
        }
    }
    return nullptr;
}

} // namespace

std::string SdpEngine::directionToString(MediaDirection dir)
{
    switch (dir) {
        case MediaDirection::SendOnly:
            return "sendonly";
        case MediaDirection::RecvOnly:
            return "recvonly";
        case MediaDirection::SendRecv:
            return "sendrecv";
        case MediaDirection::Inactive:
            return "inactive";
    }
    return "inactive";
}

MediaDirection SdpEngine::flipDirection(MediaDirection remoteDir)
{
    switch (remoteDir) {
        case MediaDirection::SendOnly:
            return MediaDirection::RecvOnly;
        case MediaDirection::RecvOnly:
            return MediaDirection::SendOnly;
        case MediaDirection::SendRecv:
            return MediaDirection::SendRecv;
        case MediaDirection::Inactive:
            return MediaDirection::Inactive;
    }
    return MediaDirection::Inactive;
}

std::optional<SdpSession> SdpEngine::parse(std::string_view sdp)
{
    SdpSession session;
    SdpMediaSection* cur = nullptr;

    size_t start = 0;
    while (start < sdp.size()) {
        size_t end = sdp.find('\n', start);
        if (end == std::string_view::npos) {
            end = sdp.size();
        }
        std::string line = trimCr(sdp.substr(start, end - start));
        start = (end < sdp.size()) ? (end + 1) : sdp.size();
        if (line.size() < 2 || line[1] != '=') {
            continue;
        }
        const char type = line[0];
        const std::string val = line.substr(2);

        if (type == 'o') {
            auto parts = split(val, ' ');
            if (parts.size() >= 3) {
                session.sessionId = parts[1];
                session.sessionVersion = parts[2];
            }
        } else if (type == 'm') {
            auto parts = split(val, ' ');
            if (parts.size() < 4) {
                continue;
            }
            SdpMediaSection m;
            if (parts[0] == "audio") {
                m.kind = MediaKind::Audio;
            } else if (parts[0] == "video") {
                m.kind = MediaKind::Video;
            } else {
                cur = nullptr;
                continue;
            }
            const auto port = parseNumber<int>(parts[1]);
            if (!port) {
                continue;
            }
            m.port = *port;
            m.protocol = parts[2];
            for (size_t i = 3; i < parts.size(); ++i) {
                const auto payloadType = parseNumber<int>(parts[i]);
                if (!payloadType) {
                    continue;
                }
                SdpCodec c;
                c.payloadType = *payloadType;
                m.codecs.push_back(std::move(c));
            }
            session.media.push_back(std::move(m));
            cur = &session.media.back();
        } else if (type == 'a') {
            if (val.starts_with("group:BUNDLE ")) {
                session.bundleMids = split(val.substr(13), ' ');
            } else if (val.starts_with("ice-ufrag:")) {
                std::string ufrag = val.substr(10);
                if (cur) {
                    cur->iceUfrag = ufrag;
                }
                if (session.iceUfrag.empty()) {
                    session.iceUfrag = ufrag;
                }
            } else if (val.starts_with("ice-pwd:")) {
                std::string pwd = val.substr(8);
                if (cur) {
                    cur->icePwd = pwd;
                }
                if (session.icePwd.empty()) {
                    session.icePwd = pwd;
                }
            } else if (val.starts_with("fingerprint:")) {
                auto parts = split(val.substr(12), ' ');
                if (parts.size() >= 2) {
                    if (cur) {
                        cur->fingerprintAlg = parts[0];
                        cur->fingerprint = parts[1];
                    }
                    if (session.fingerprint.empty()) {
                        session.fingerprintAlg = parts[0];
                        session.fingerprint = parts[1];
                    }
                }
            } else if (val.starts_with("setup:")) {
                std::string setup = val.substr(6);
                if (cur) {
                    cur->setup = setup;
                } else {
                    session.setup = setup;
                }
            } else if (val.starts_with("candidate:")) {
                if (cur) {
                    cur->candidates.push_back(val);
                } else {
                    session.candidates.push_back(val);
                }
            } else if (cur) {
                if (val.starts_with("mid:")) {
                    cur->mid = val.substr(4);
                } else if (val == "sendonly") {
                    cur->direction = MediaDirection::SendOnly;
                } else if (val == "recvonly") {
                    cur->direction = MediaDirection::RecvOnly;
                } else if (val == "sendrecv") {
                    cur->direction = MediaDirection::SendRecv;
                } else if (val == "inactive") {
                    cur->direction = MediaDirection::Inactive;
                } else if (val == "rtcp-mux") {
                    cur->rtcpMux = true;
                } else if (val.starts_with("msid:")) {
                    cur->msid = val.substr(5);
                } else if (val.starts_with("rtpmap:")) {
                    auto spacePos = val.find(' ');
                    const auto pt = spacePos != std::string::npos
                                        ? parseNumber<int>(std::string_view(val).substr(7, spacePos - 7))
                                        : std::nullopt;
                    if (spacePos != std::string::npos && pt) {
                        auto specs = split(std::string_view(val).substr(spacePos + 1), '/');
                        if (auto* c = findCodecByPt(*cur, *pt); c && specs.size() >= 2) {
                            c->name = specs[0];
                            if (const auto clockRate = parseNumber<int>(specs[1])) {
                                c->clockRate = *clockRate;
                            }
                            if (specs.size() >= 3) {
                                if (const auto channels = parseNumber<int>(specs[2])) {
                                    c->channels = *channels;
                                }
                            }
                        }
                    }
                } else if (val.starts_with("fmtp:")) {
                    auto spacePos = val.find(' ');
                    if (spacePos != std::string::npos) {
                        if (const auto pt = parseNumber<int>(
                                std::string_view(val).substr(5, spacePos - 5))) {
                            if (auto* c = findCodecByPt(*cur, *pt)) {
                                c->fmtp = val.substr(spacePos + 1);
                            }
                        }
                    }
                } else if (val.starts_with("rtcp-fb:")) {
                    auto spacePos = val.find(' ');
                    if (spacePos != std::string::npos) {
                        if (const auto pt = parseNumber<int>(
                                std::string_view(val).substr(8, spacePos - 8))) {
                            if (auto* c = findCodecByPt(*cur, *pt)) {
                                c->rtcpFb.push_back(val.substr(spacePos + 1));
                            }
                        }
                    }
                } else if (val.starts_with("extmap:")) {
                    auto spacePos = val.find(' ');
                    if (spacePos != std::string::npos) {
                        std::string_view idPart = std::string_view(val).substr(7, spacePos - 7);
                        const auto slash = idPart.find('/');
                        if (slash != std::string_view::npos) {
                            idPart = idPart.substr(0, slash);
                        }
                        if (const auto id = parseNumber<int>(idPart)) {
                            SdpExtmap ext;
                            ext.id = *id;
                            ext.uri = val.substr(spacePos + 1);
                            cur->extmaps.push_back(std::move(ext));
                        }
                    }
                } else if (val.starts_with("ssrc:")) {
                    auto spacePos = val.find(' ');
                    const auto ssrcValue = spacePos != std::string::npos
                                               ? parseNumber<uint32_t>(
                                                     std::string_view(val).substr(5, spacePos - 5))
                                               : std::nullopt;
                    if (spacePos != std::string::npos && ssrcValue) {
                        const uint32_t ssrc = *ssrcValue;
                        std::string attr = val.substr(spacePos + 1);
                        auto it = std::ranges::find_if(
                            cur->ssrcs, [&](const SdpSsrc& s) { return s.ssrc == ssrc; });
                        if (it == cur->ssrcs.end()) {
                            cur->ssrcs.push_back(SdpSsrc{ssrc, "", ""});
                            it = std::prev(cur->ssrcs.end());
                        }
                        if (attr.starts_with("cname:")) {
                            it->cname = attr.substr(6);
                        } else if (attr.starts_with("msid:")) {
                            it->msid = attr.substr(5);
                            if (cur->msid.empty()) {
                                cur->msid = it->msid;
                            }
                        }
                    }
                } else if (val.starts_with("rid:")) {
                    auto spacePos = val.find(' ');
                    std::string rid = (spacePos != std::string::npos)
                        ? val.substr(4, spacePos - 4)
                        : val.substr(4);
                    if (!rid.empty() && std::ranges::find(cur->rids, rid) == cur->rids.end()) {
                        cur->rids.push_back(std::move(rid));
                    }
                    if (spacePos != std::string::npos && cur->simulcastDirection.empty()) {
                        std::string dirToken = val.substr(spacePos + 1);
                        if (dirToken.starts_with("send")) {
                            cur->simulcastDirection = "send";
                        } else if (dirToken.starts_with("recv")) {
                            cur->simulcastDirection = "recv";
                        }
                    }
                } else if (val.starts_with("simulcast:")) {
                    auto parts = split(val.substr(10), ' ');
                    if (parts.size() >= 2 && (parts[0] == "send" || parts[0] == "recv")) {
                        cur->simulcastDirection = parts[0];
                        auto ridTokens = split(parts[1], ';');
                        for (auto& token : ridTokens) {
                            if (!token.empty() && token.front() == '~') {
                                token.erase(token.begin());
                            }
                            if (!token.empty() && std::ranges::find(cur->rids, token) == cur->rids.end()) {
                                cur->rids.push_back(std::move(token));
                            }
                        }
                    }
                }
            }
        }
    }

    if (session.media.empty()) {
        return std::nullopt;
    }
    return session;
}

std::string SdpEngine::serialize(const SdpSession& session)
{
    std::string out;
    out.reserve(1024);
    out += "v=0\r\no=- ";
    out += session.sessionId;
    out += ' ';
    out += session.sessionVersion;
    out += " IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n";
    if (!session.bundleMids.empty()) {
        out += "a=group:BUNDLE";
        for (const auto& mid : session.bundleMids) {
            out += ' ';
            out += mid;
        }
        out += "\r\n";
    }
    out += "a=extmap-allow-mixed\r\na=msid-semantic: WMS *\r\n";

    for (const auto& m : session.media) {
        out += "m=";
        out += (m.kind == MediaKind::Audio) ? "audio" : "video";
        out += ' ';
        appendNumber(out, m.port);
        out += ' ';
        out += m.protocol;
        for (const auto& c : m.codecs) {
            out += ' ';
            appendNumber(out, c.payloadType);
        }
        out += "\r\nc=IN IP4 0.0.0.0\r\na=rtcp:9 IN IP4 0.0.0.0\r\n";
        const std::string& ufrag = !m.iceUfrag.empty() ? m.iceUfrag : session.iceUfrag;
        const std::string& pwd = !m.icePwd.empty() ? m.icePwd : session.icePwd;
        const std::string& fpAlg = !m.fingerprintAlg.empty() ? m.fingerprintAlg : session.fingerprintAlg;
        const std::string& fp = !m.fingerprint.empty() ? m.fingerprint : session.fingerprint;
        const std::string& setup = !m.setup.empty() ? m.setup : session.setup;
        if (!ufrag.empty()) {
            out += "a=ice-ufrag:";
            out += ufrag;
            out += "\r\n";
        }
        if (!pwd.empty()) {
            out += "a=ice-pwd:";
            out += pwd;
            out += "\r\n";
        }
        out += "a=ice-options:trickle\r\n";
        if (!fp.empty()) {
            out += "a=fingerprint:";
            out += fpAlg;
            out += ' ';
            out += fp;
            out += "\r\n";
        }
        out += "a=setup:";
        out += setup;
        out += "\r\n";
        if (!m.mid.empty()) {
            out += "a=mid:";
            out += m.mid;
            out += "\r\n";
        }
        for (const auto& ext : m.extmaps) {
            out += "a=extmap:";
            appendNumber(out, ext.id);
            out += ' ';
            out += ext.uri;
            out += "\r\n";
        }
        out += "a=";
        out += directionToString(m.direction);
        out += "\r\n";
        if (!m.msid.empty()) {
            out += "a=msid:";
            out += m.msid;
            out += "\r\n";
        }
        if (m.rtcpMux) {
            out += "a=rtcp-mux\r\n";
        }
        for (const auto& c : m.codecs) {
            out += "a=rtpmap:";
            appendNumber(out, c.payloadType);
            out += ' ';
            out += c.name;
            out += '/';
            appendNumber(out, c.clockRate);
            if (c.channels > 0) {
                out += '/';
                appendNumber(out, c.channels);
            }
            out += "\r\n";
            for (const auto& fb : c.rtcpFb) {
                out += "a=rtcp-fb:";
                appendNumber(out, c.payloadType);
                out += ' ';
                out += fb;
                out += "\r\n";
            }
            if (!c.fmtp.empty()) {
                out += "a=fmtp:";
                appendNumber(out, c.payloadType);
                out += ' ';
                out += c.fmtp;
                out += "\r\n";
            }
        }
        for (const auto& ssrc : m.ssrcs) {
            const std::string_view cname = ssrc.cname.empty() ? std::string_view("framedag") : std::string_view(ssrc.cname);
            out += "a=ssrc:";
            appendNumber(out, ssrc.ssrc);
            out += " cname:";
            out += cname;
            out += "\r\n";
            if (!ssrc.msid.empty()) {
                out += "a=ssrc:";
                appendNumber(out, ssrc.ssrc);
                out += " msid:";
                out += ssrc.msid;
                out += "\r\n";
            }
        }
        if (!m.rids.empty()) {
            const std::string_view scDir = m.simulcastDirection.empty() ? std::string_view("recv") : std::string_view(m.simulcastDirection);
            for (const auto& rid : m.rids) {
                out += "a=rid:";
                out += rid;
                out += ' ';
                out += scDir;
                out += "\r\n";
            }
            out += "a=simulcast:";
            out += scDir;
            out += ' ';
            for (size_t ri = 0; ri < m.rids.size(); ++ri) {
                if (ri > 0) {
                    out += ';';
                }
                out += m.rids[ri];
            }
            out += "\r\n";
        }
        for (const auto& cand : m.candidates) {
            if (!cand.starts_with("a=")) {
                out += "a=";
            }
            out += cand;
            out += "\r\n";
        }
    }
    return out;
}
NegotiatedAnswer SdpEngine::negotiateAnswer(const SdpSession& remoteOffer,
                                            const LocalSdpParams& localParams)
{
    NegotiatedAnswer result;
    result.answer.sessionId = remoteOffer.sessionId;
    result.answer.sessionVersion = "2";
    result.answer.iceUfrag = localParams.iceUfrag;
    result.answer.icePwd = localParams.icePwd;
    result.answer.fingerprintAlg = "sha-256";
    result.answer.fingerprint = localParams.fingerprint;
    result.answer.setup = negotiateSetup(remoteOffer.setup);

    size_t videoSsrcIdx = 0;
    size_t audioSsrcIdx = 0;

    for (size_t i = 0; i < remoteOffer.media.size(); ++i) {
        const auto& rm = remoteOffer.media[i];
        SdpMediaSection am;
        am.kind = rm.kind;
        am.port = 9;
        am.protocol = "UDP/TLS/RTP/SAVPF";
        am.mid = rm.mid.empty() ? std::to_string(i) : rm.mid;
        am.direction = flipDirection(rm.direction);
        am.rtcpMux = true;
        am.iceUfrag = localParams.iceUfrag;
        am.icePwd = localParams.icePwd;
        am.fingerprintAlg = "sha-256";
        am.fingerprint = localParams.fingerprint;
        am.setup = negotiateSetup(!rm.setup.empty() ? rm.setup : remoteOffer.setup);

        // Select first supported codec (preferring VP8/H264/Opus in remote offer order).
        for (const auto& rc : rm.codecs) {
            if (rm.kind == MediaKind::Audio && isSupportedAudioCodec(rc.name)) {
                am.codecs.push_back(rc);
                break;
            }
            if (rm.kind == MediaKind::Video && isSupportedVideoCodec(rc.name)) {
                SdpCodec chosen = rc;
                auto ensureFb = [&](const std::string& fb) {
                    if (std::ranges::find(chosen.rtcpFb, fb) == chosen.rtcpFb.end()) {
                        chosen.rtcpFb.push_back(fb);
                    }
                };
                ensureFb("nack");
                ensureFb("nack pli");
                ensureFb("ccm fir");
                ensureFb("goog-remb");
                ensureFb("transport-cc");
                am.codecs.push_back(std::move(chosen));
                break;
            }
        }

        if (am.codecs.empty()) {
            am.port = 0;
            am.direction = MediaDirection::Inactive;
        }

        for (const auto& ext : rm.extmaps) {
            if (ext.uri == kExtMid || ext.uri == kExtTransportCc ||
                ext.uri == kExtRid || ext.uri == kExtAbsSendTime) {
                am.extmaps.push_back(ext);
            }
        }

        if (rm.kind == MediaKind::Video && !rm.rids.empty()) {
            am.rids = rm.rids;
            am.simulcastDirection = (rm.simulcastDirection == "recv") ? "send" : "recv";
        }

        NegotiatedTrack nt;
        nt.mid = am.mid;
        nt.msid = rm.msid;
        nt.kind = am.kind;
        nt.localDirection = am.direction;
        if (!am.codecs.empty()) {
            nt.codecName = toUpper(am.codecs.front().name);
            nt.negotiatedPayloadType = am.codecs.front().payloadType;
        }
        nt.transportCcExtId = findExtId(am.extmaps, kExtTransportCc);
        nt.midExtId = findExtId(am.extmaps, kExtMid);
        nt.ridExtId = findExtId(am.extmaps, kExtRid);
        nt.absSendTimeExtId = findExtId(am.extmaps, kExtAbsSendTime);
        nt.rids = am.rids;
        if (!rm.ssrcs.empty()) {
            nt.remoteSsrc = rm.ssrcs.front().ssrc;
        }

        if (am.direction == MediaDirection::SendOnly || am.direction == MediaDirection::SendRecv) {
            uint32_t localSsrc = 0;
            if (am.kind == MediaKind::Video && videoSsrcIdx < localParams.videoSsrcsToAssign.size()) {
                localSsrc = localParams.videoSsrcsToAssign[videoSsrcIdx++];
            } else if (am.kind == MediaKind::Audio && audioSsrcIdx < localParams.audioSsrcsToAssign.size()) {
                localSsrc = localParams.audioSsrcsToAssign[audioSsrcIdx++];
            }
            if (localSsrc != 0) {
                nt.localSsrc = localSsrc;
                am.msid = "framedag-stream " + am.mid;
                am.ssrcs.push_back(SdpSsrc{localSsrc, "framedag", am.msid});
            }
        }

        if (am.direction != MediaDirection::Inactive) {
            for (const auto& cand : localParams.iceCandidates) {
                if (std::ranges::find(am.candidates, cand) == am.candidates.end()) {
                    am.candidates.push_back(cand);
                }
            }
        }
        result.answer.bundleMids.push_back(am.mid);
        result.answer.media.push_back(std::move(am));
        result.tracks.push_back(std::move(nt));
    }

    result.answerSdp = serialize(result.answer);
    return result;
}

GeneratedOffer SdpEngine::generateOffer(const LocalSdpParams& localParams)
{
    GeneratedOffer result;
    result.offer.sessionId = "2000000";
    result.offer.sessionVersion = "2";
    result.offer.iceUfrag = localParams.iceUfrag;
    result.offer.icePwd = localParams.icePwd;
    result.offer.fingerprintAlg = "sha-256";
    result.offer.fingerprint = localParams.fingerprint;
    result.offer.setup = "actpass";

    for (size_t i = 0; i < localParams.offerTracks.size(); ++i) {
        const auto& t = localParams.offerTracks[i];
        SdpMediaSection m;
        m.kind = t.kind;
        m.port = 9;
        m.protocol = "UDP/TLS/RTP/SAVPF";
        m.mid = t.mid.empty() ? std::to_string(i) : t.mid;
        m.direction = t.direction;
        m.rtcpMux = true;
        m.iceUfrag = localParams.iceUfrag;
        m.icePwd = localParams.icePwd;
        m.fingerprintAlg = "sha-256";
        m.fingerprint = localParams.fingerprint;
        m.setup = "actpass";
        m.msid = t.msid.empty() ? ("framedag-stream " + m.mid) : t.msid;

        m.extmaps.push_back(SdpExtmap{1, kExtMid});
        int ridExtId = 0;
        int absSendTimeExtId = 0;
        if (t.kind == MediaKind::Video) {
            absSendTimeExtId = 2;
            m.extmaps.push_back(SdpExtmap{absSendTimeExtId, kExtAbsSendTime});
            m.extmaps.push_back(SdpExtmap{3, kExtTransportCc});
            if (!t.simulcastRids.empty()) {
                ridExtId = 4;
                m.extmaps.push_back(SdpExtmap{ridExtId, kExtRid});
                m.rids = t.simulcastRids;
                m.simulcastDirection = "send";
            }

            if (!t.preferredCodecs.empty()) {
                for (const auto& name : t.preferredCodecs) {
                    if (isSupportedVideoCodec(name)) {
                        SdpCodec c = makeDefaultVideoCodec(name);
                        if (c.payloadType >= 0) {
                            m.codecs.push_back(std::move(c));
                        }
                    }
                }
            }
            if (m.codecs.empty()) {
                m.codecs = {
                    makeDefaultVideoCodec("VP8"),
                    makeDefaultVideoCodec("VP9"),
                    makeDefaultVideoCodec("H264"),
                    makeDefaultVideoCodec("H265"),
                    makeDefaultVideoCodec("AV1"),
                };
            }
        } else {
            if (!t.preferredCodecs.empty()) {
                for (const auto& name : t.preferredCodecs) {
                    const std::string u = toUpper(name);
                    if (u == "OPUS") {
                        m.codecs.push_back(SdpCodec{111, "opus", 48000, 2, "minptime=10;useinbandfec=1", {}});
                    } else if (u == "PCMU") {
                        m.codecs.push_back(SdpCodec{0, "PCMU", 8000, 1, "", {}});
                    } else if (u == "PCMA") {
                        m.codecs.push_back(SdpCodec{8, "PCMA", 8000, 1, "", {}});
                    }
                }
            }
            if (m.codecs.empty()) {
                SdpCodec opus{111, "opus", 48000, 2, "minptime=10;useinbandfec=1", {}};
                SdpCodec pcmu{0, "PCMU", 8000, 1, "", {}};
                m.codecs = {opus, pcmu};
            }
        }

        if (t.ssrc != 0) {
            m.ssrcs.push_back(SdpSsrc{t.ssrc, t.cname, m.msid});
        }

        NegotiatedTrack nt;
        nt.mid = m.mid;
        nt.msid = m.msid;
        nt.kind = m.kind;
        nt.localDirection = m.direction;
        nt.codecName = toUpper(m.codecs.front().name);
        nt.negotiatedPayloadType = m.codecs.front().payloadType;
        nt.localSsrc = t.ssrc;
        nt.midExtId = 1;
        nt.transportCcExtId = (t.kind == MediaKind::Video) ? 3 : 0;
        nt.ridExtId = ridExtId;
        nt.absSendTimeExtId = absSendTimeExtId;
        nt.rids = m.rids;

        if (m.direction != MediaDirection::Inactive) {
            for (const auto& cand : localParams.iceCandidates) {
                if (std::ranges::find(m.candidates, cand) == m.candidates.end()) {
                    m.candidates.push_back(cand);
                }
            }
        }
        result.offer.bundleMids.push_back(m.mid);
        result.offer.media.push_back(std::move(m));
        result.tracks.push_back(std::move(nt));
    }

    result.offerSdp = serialize(result.offer);
    return result;
}

} // namespace framedag_webrtc

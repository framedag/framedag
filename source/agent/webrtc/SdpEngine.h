// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_WEBRTC_SDP_ENGINE_H_
#define FRAMEDAG_WEBRTC_SDP_ENGINE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace framedag_webrtc {

enum class MediaKind {
    Audio,
    Video,
};

enum class MediaDirection {
    SendOnly,
    RecvOnly,
    SendRecv,
    Inactive,
};

struct SdpCodec {
    int payloadType = -1;
    std::string name; // e.g., "opus", "VP8", "VP9", "H264", "H265", "AV1", "PCMU", "PCMA"
    int clockRate = 90000;
    int channels = 0; // 0 for video
    std::string fmtp;
    std::vector<std::string> rtcpFb;
};

struct SdpExtmap {
    int id = 0;
    std::string uri;
};

struct SdpSsrc {
    uint32_t ssrc = 0;
    std::string cname;
    std::string msid;
};

struct SdpMediaSection {
    MediaKind kind = MediaKind::Video;
    int port = 9;
    std::string protocol = "UDP/TLS/RTP/SAVPF";
    std::string mid;
    MediaDirection direction = MediaDirection::SendRecv;
    bool rtcpMux = true;
    std::string iceUfrag;
    std::string icePwd;
    std::string fingerprintAlg;
    std::string fingerprint;
    std::string setup = "actpass";
    std::string msid;
    std::vector<SdpCodec> codecs;
    std::vector<SdpExtmap> extmaps;
    std::vector<SdpSsrc> ssrcs;
    std::vector<std::string> rids; // Parsed from a=rid / a=simulcast
    std::string simulcastDirection; // "send" or "recv"
    std::vector<std::string> candidates;
};

struct SdpSession {
    std::string sessionId = "1000000";
    std::string sessionVersion = "2";
    std::vector<std::string> bundleMids;
    std::string iceUfrag;
    std::string icePwd;
    std::string fingerprintAlg = "sha-256";
    std::string fingerprint;
    std::string setup = "actpass";
    std::vector<std::string> candidates;
    std::vector<SdpMediaSection> media;
};

struct LocalTrackOffer {
    MediaKind kind = MediaKind::Video;
    std::string mid;
    std::string msid;
    MediaDirection direction = MediaDirection::SendOnly;
    uint32_t ssrc = 0;
    std::string cname = "framedag";
    std::vector<std::string> preferredCodecs; // empty = defaults
    std::vector<std::string> simulcastRids;   // optional a=rid send + a=simulcast:send
};

struct LocalSdpParams {
    std::string iceUfrag;
    std::string icePwd;
    std::string fingerprint;
    std::vector<uint32_t> videoSsrcsToAssign;
    std::vector<uint32_t> audioSsrcsToAssign;
    std::vector<std::string> iceCandidates;
    std::vector<LocalTrackOffer> offerTracks;
};

struct NegotiatedTrack {
    std::string mid;
    std::string msid;
    MediaKind kind = MediaKind::Video;
    MediaDirection localDirection = MediaDirection::RecvOnly;
    std::string codecName;
    int negotiatedPayloadType = -1;
    uint32_t remoteSsrc = 0;
    uint32_t localSsrc = 0;
    int transportCcExtId = 0;
    int midExtId = 0;
    int ridExtId = 0;
    int absSendTimeExtId = 0;
    std::vector<std::string> rids;
};

struct NegotiatedAnswer {
    SdpSession answer;
    std::string answerSdp;
    std::vector<NegotiatedTrack> tracks;
};

struct GeneratedOffer {
    SdpSession offer;
    std::string offerSdp;
    std::vector<NegotiatedTrack> tracks;
};

class SdpEngine {
public:
    [[nodiscard]] static std::optional<SdpSession> parse(std::string_view sdp);
    [[nodiscard]] static std::string serialize(const SdpSession& session);
    [[nodiscard]] static NegotiatedAnswer negotiateAnswer(const SdpSession& remoteOffer,
                                            const LocalSdpParams& localParams);
    [[nodiscard]] static GeneratedOffer generateOffer(const LocalSdpParams& localParams);

    [[nodiscard]] static std::string directionToString(MediaDirection dir);
    [[nodiscard]] static MediaDirection flipDirection(MediaDirection remoteDir);
};

} // namespace framedag_webrtc

#endif // FRAMEDAG_WEBRTC_SDP_ENGINE_H_

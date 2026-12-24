// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_WEBRTC_TRANSPORT_H_
#define FRAMEDAG_WEBRTC_TRANSPORT_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <MediaFramePipeline.h>
#include <RtcAdapter.h>
#include <logger.h>

#include "DtlsSrtpTransport.h"
#include "IceTransport.h"
#include "SdpEngine.h"

namespace framedag_webrtc {

struct TrackInfo {
    std::string trackId;
    std::string mid;
    MediaKind kind = MediaKind::Video;
    MediaDirection localDirection = MediaDirection::RecvOnly;
    std::string codecName;
    framedag_base::FrameFormat format = framedag_base::FRAME_FORMAT_UNKNOWN;
    uint32_t remoteSsrc = 0;
    uint32_t localSsrc = 0;
    int negotiatedPt = -1;
    std::vector<std::string> rids;
};

class WebRtcTransport {
    DECLARE_LOGGER();

public:
    struct Config {
        std::string transportId;
        uint16_t minPort = 0;
        uint16_t maxPort = 0;
        std::string stunServer;
        uint16_t stunPort = 0;
        std::string turnServer;
        uint16_t turnPort = 0;
        std::string turnUsername;
        std::string turnPassword;
        std::string turnTransport = "udp";
        bool includeLoopback = false;
        std::shared_ptr<DtlsCertificate> cert;
    };

    struct Callbacks {
        std::function<void(const std::string& type, const std::string& sdp)> onLocalDescription;
        std::function<void(const std::string& candidate)> onLocalCandidate;
        std::function<void()> onTransportReady;
        std::function<void(const std::string& reason)> onTransportFailed;
        std::function<void(const TrackInfo& track)> onTrackAdded;
        std::function<void(const std::string& trackId)> onTrackRemoved;
        std::function<void(const std::string& operationId)> onTracksCompleted;
        std::function<void(const std::string& trackId, int width, int height, const std::string& codec)> onMediaUpdate;
    };

    WebRtcTransport(Config config, Callbacks callbacks);
    ~WebRtcTransport();

    WebRtcTransport(const WebRtcTransport&) = delete;
    WebRtcTransport& operator=(const WebRtcTransport&) = delete;

    const std::string& id() const { return m_config.transportId; }
    bool isReady() const { return m_dtls && m_dtls->isReady(); }

    // Offerer role
    std::string createOffer(const std::vector<LocalTrackOffer>& tracks);
    bool processSignalingAnswer(const std::string& answerSdp);

    // Answerer role (typical browser -> server flow)
    bool processSignalingOffer(const std::string& offerSdp, std::string* outAnswerSdp = nullptr);

    bool addRemoteCandidate(const std::string& candidateLine);

    framedag_base::FrameSource* getInboundTrackSource(const std::string& trackId);
    framedag_base::FrameDestination* getOutboundTrackDest(const std::string& trackId);
    bool setTrackEnabled(const std::string& trackId, bool enabled);
    bool setPreferredSimulcastRid(const std::string& trackId, const std::string& rid);
    bool setPreferredSvcLayers(const std::string& trackId, int spatialId, int temporalId);
    std::vector<TrackInfo> getTracks() const;

    void close();

private:
    class InboundVideoTrack;
    class InboundAudioTrack;
    class OutboundVideoTrack;
    class OutboundAudioTrack;

    bool ensureIceStarted(bool controlling);
    void maybeStartDtls();
    void registerTracks(const std::vector<NegotiatedTrack>& tracks, const std::string& operationId);
    void onIceStateChanged(IceState state);
    void onDecryptedRtp(std::span<const uint8_t> data);
    void onDecryptedRtcp(std::span<const uint8_t> data);
    void sendRawRtp(std::span<const uint8_t> data, int internalPt, int negotiatedPt);
    void sendRawRtcp(std::span<const uint8_t> data);

    static framedag_base::FrameFormat codecNameToFormat(const std::string& name);
    static int formatToInternalPt(framedag_base::FrameFormat format);

    Config m_config;
    Callbacks m_callbacks;
    std::shared_ptr<DtlsCertificate> m_cert;

    std::unique_ptr<IceTransport> m_ice;
    std::unique_ptr<DtlsSrtpTransport> m_dtls;
    rtc_adapter::UniqueRtcAdapter m_rtcAdapter;

    mutable std::mutex m_mutex;
    bool m_closed = false;
    bool m_iceConnected = false;
    bool m_remoteDescSet = false;
    bool m_dtlsStarted = false;
    bool m_gatheringDone = false;
    std::condition_variable m_gatherCv;
    std::vector<std::string> m_localCandidates;

    std::unordered_map<std::string, TrackInfo> m_trackInfos;
    std::unordered_map<std::string, std::unique_ptr<InboundVideoTrack>> m_inboundVideo;
    std::unordered_map<std::string, std::unique_ptr<InboundAudioTrack>> m_inboundAudio;
    std::unordered_map<std::string, std::unique_ptr<OutboundVideoTrack>> m_outboundVideo;
    std::unordered_map<std::string, std::unique_ptr<OutboundAudioTrack>> m_outboundAudio;

    std::unordered_map<uint32_t, InboundVideoTrack*> m_videoBySsrc;
    std::unordered_map<uint32_t, InboundAudioTrack*> m_audioBySsrc;
    std::unordered_map<int, InboundVideoTrack*> m_videoByPt;
    std::unordered_map<int, InboundAudioTrack*> m_audioByPt;
};

} // namespace framedag_webrtc

#endif // FRAMEDAG_WEBRTC_TRANSPORT_H_

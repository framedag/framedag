// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_MEDIA_HUB_MEDIA_AGENT_BRIDGE_H_
#define FRAMEDAG_MEDIA_HUB_MEDIA_AGENT_BRIDGE_H_

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <grpcpp/grpcpp.h>

#include <logger.h>

#include "MediaHubConfig.h"
#include "analytics_agent.grpc.pb.h"
#include "audio_agent.grpc.pb.h"
#include "cluster_manager.grpc.pb.h"
#include "media_hub.grpc.pb.h"
#include "recording_agent.grpc.pb.h"
#include "platform_agent.grpc.pb.h"
#include "sip_gateway.grpc.pb.h"
#include "streaming_agent.grpc.pb.h"
#include "video_agent.grpc.pb.h"
#include "webrtc_agent.grpc.pb.h"

namespace framedag_media_hub {

struct InternalTrackEndpoint {
    std::string id;
    std::string ip;
    int32_t port = 0;
};

struct WebRtcTrackSpec {
    std::string mid;
    std::string type; // "audio" | "video"
    std::string from;
};

class MediaAgentBridge {
    DECLARE_LOGGER();

public:
    using ProgressCallback =
        std::function<void(const std::string& endpoint, const framedag::ProgressNotification& notif)>;

    explicit MediaAgentBridge(MediaHubConfig config);
    ~MediaAgentBridge();

    MediaAgentBridge(const MediaAgentBridge&) = delete;
    MediaAgentBridge& operator=(const MediaAgentBridge&) = delete;
    MediaAgentBridge(MediaAgentBridge&&) = delete;
    MediaAgentBridge& operator=(MediaAgentBridge&&) = delete;

    void stopAllListeners();

    // Cluster Manager helpers
    bool scheduleAgent(const std::string& purpose,
                       const std::string& task,
                       std::string& endpointOut,
                       std::string& errorOut);
    bool registerMediaHubWorker(const std::string& sessionId, std::string& errorOut);
    void sendClusterKeepAlive();
    void unregisterMediaHubWorker();

    // WebRTC Agent helpers
    bool resolveWebRtcAgent(const std::string& task, std::string& endpointOut, std::string& err);
    bool createTransport(const std::string& endpoint,
                         const std::string& transportId,
                         const std::string& controller,
                         std::string& err);
    bool destroyTransport(const std::string& endpoint, const std::string& transportId);
    bool processSignaling(const std::string& endpoint,
                          const std::string& transportId,
                          const framedag::webrtc_agent::SignalingMessage& sig,
                          std::string& err);
    bool webrtcPublish(const std::string& endpoint,
                       const std::string& pubId,
                       const std::string& transportId,
                       const std::vector<WebRtcTrackSpec>& tracks,
                       const std::string& owner,
                       std::string& err);
    bool webrtcUnpublish(const std::string& endpoint, const std::string& pubId);
    bool webrtcSubscribe(const std::string& endpoint,
                         const std::string& subId,
                         const std::string& transportId,
                         const std::vector<WebRtcTrackSpec>& tracks,
                         std::string& err);
    bool webrtcUnsubscribe(const std::string& endpoint, const std::string& subId);
    bool webrtcLinkup(const std::string& endpoint,
                      const std::string& subId,
                      const InternalTrackEndpoint* audioSrc,
                      const InternalTrackEndpoint* videoSrc,
                      std::string& err);
    bool webrtcCutoff(const std::string& endpoint, const std::string& subId);
    bool webrtcSessionControl(const std::string& endpoint,
                              const std::string& sessionId,
                              const std::string& direction,
                              const std::string& action,
                              const std::vector<std::string>& tracks,
                              std::string& err);
    bool webrtcGetInternalAddress(const std::string& endpoint,
                                  std::string& ipOut,
                                  int32_t& portOut,
                                  std::string& err);

    // Audio Agent helpers
    bool resolveAudioAgent(const std::string& task, std::string& endpointOut, std::string& err);
    bool initAudioMixer(const std::string& endpoint,
                        const std::string& sessionId,
                        const std::string& label,
                        std::string& err);
    bool deinitAudioMixer(const std::string& endpoint);
    bool audioAddInput(const std::string& endpoint,
                       const std::string& mediaStreamId,
                       const std::string& owner,
                       const std::string& codec,
                       std::string& err);
    bool audioRemoveInput(const std::string& endpoint, const std::string& mediaStreamId);
    bool audioLinkup(const std::string& endpoint,
                     const std::string& mediaStreamId,
                     const InternalTrackEndpoint& audioSrc,
                     std::string& err);
    bool audioCutoff(const std::string& endpoint, const std::string& mediaStreamId);
    bool audioGenerate(const std::string& endpoint,
                       const std::string& forWhom,
                       const std::string& codec,
                       std::string& outStreamId,
                       std::string& err);
    bool audioDegenerate(const std::string& endpoint, const std::string& outStreamId);
    bool audioGetInternalAddress(const std::string& endpoint,
                                 std::string& ipOut,
                                 int32_t& portOut,
                                 std::string& err);

    // Video Agent helpers
    bool resolveVideoAgent(const std::string& task, std::string& endpointOut, std::string& err);
    bool initVideoMixer(const std::string& endpoint,
                        const std::string& sessionId,
                        const std::string& label,
                        int width,
                        int height,
                        int fps,
                        std::string& err);
    bool deinitVideoMixer(const std::string& endpoint);
    bool videoAddInput(const std::string& endpoint,
                       const std::string& mediaStreamId,
                       const std::string& codec,
                       std::string& err);
    bool videoRemoveInput(const std::string& endpoint, const std::string& mediaStreamId);
    bool videoLinkup(const std::string& endpoint,
                     const std::string& mediaStreamId,
                     const InternalTrackEndpoint& videoSrc,
                     std::string& err);
    bool videoCutoff(const std::string& endpoint, const std::string& mediaStreamId);
    bool videoGenerate(const std::string& endpoint,
                       const std::string& codec,
                       int width,
                       int height,
                       int fps,
                       std::string& outStreamId,
                       std::string& err);
    bool videoDegenerate(const std::string& endpoint, const std::string& outStreamId);
    bool videoSetRegion(const std::string& endpoint,
                        const std::string& mediaStreamId,
                        const std::string& regionId,
                        std::string& err);
    bool videoSetPrimary(const std::string& endpoint,
                         const std::string& mediaStreamId,
                         std::string& err);
    bool videoGetInternalAddress(const std::string& endpoint,
                                 std::string& ipOut,
                                 int32_t& portOut,
                                 std::string& err);

    // Notification listener streams
    void startWebRtcListener(const std::string& endpoint,
                             const std::string& listenerId,
                             ProgressCallback cb);
    void startAudioListener(const std::string& endpoint,
                            const std::string& listenerId,
                            ProgressCallback cb);
    void startVideoListener(const std::string& endpoint,
                            const std::string& listenerId,
                            ProgressCallback cb);

    // Extension agents (Recording / Streaming / Analytics / SIP / Cascading)
    bool resolveRecordingAgent(const std::string& task, std::string& endpointOut, std::string& err);
    bool startRecording(const std::string& endpoint,
                        const framedag::recording_agent::StartRecordingRequest& req,
                        framedag::recording_agent::RecordingInfo& repOut,
                        std::string& err);
    bool stopRecording(const std::string& endpoint, const std::string& recId, std::string& err);

    bool resolveStreamingAgent(const std::string& task, std::string& endpointOut, std::string& err);
    bool startStreamingOut(const std::string& endpoint,
                           const framedag::streaming_agent::StreamingOutRequest& req,
                           framedag::streaming_agent::StreamingSessionInfo& repOut,
                           std::string& err);
    bool stopStreamingOut(const std::string& endpoint, const std::string& id, std::string& err);
    bool startStreamingIn(const std::string& endpoint,
                          const framedag::streaming_agent::StreamingInAgentRequest& req,
                          framedag::streaming_agent::StreamingSessionInfo& repOut,
                          std::string& err);
    bool stopStreamingIn(const std::string& endpoint, const std::string& id, std::string& err);

    bool resolveAnalyticsAgent(const std::string& task, std::string& endpointOut, std::string& err);
    bool resolvePlatformAgent(const std::string& targetAgentId,
                              const std::string& task,
                              std::string& endpointOut,
                              std::string& agentIdOut,
                              std::string& err);
    bool startPlatformMediaSession(const std::string& endpoint,
                                   const framedag::platform_agent::StartMediaSessionRequest& req,
                                   framedag::platform_agent::MediaSessionInfo& repOut,
                                   std::string& err);
    bool stopPlatformMediaSession(const std::string& endpoint,
                                  const std::string& id,
                                  std::string& err);
    bool startAnalysis(const std::string& endpoint,
                       const framedag::analytics_agent::StartAnalysisRequest& req,
                       framedag::analytics_agent::AnalysisSessionInfo& repOut,
                       std::string& err);
    bool stopAnalysis(const std::string& endpoint, const std::string& id, std::string& err);

    bool resolveSipGateway(const std::string& task, std::string& endpointOut, std::string& err);
    bool sipMakeCall(const std::string& endpoint,
                     const framedag::sip_gateway::SipMakeCallRequest& req,
                     framedag::sip_gateway::SipCallInfo& repOut,
                     std::string& err);
    bool sipEndCall(const std::string& endpoint, const std::string& callId, std::string& err);
    bool sipListCalls(const std::string& endpoint,
                      framedag::sip_gateway::SipCallList& repOut,
                      std::string& err);

    bool getRemoteStreamAddress(const std::string& remoteConfEndpoint,
                                const std::string& mediaStreamId,
                                std::string& ipOut,
                                int32_t& portOut,
                                framedag::media_hub::MediaStream* infoOut,
                                std::string& err);

private:
    struct StreamListener {
        std::unique_ptr<grpc::ClientContext> ctx;
        std::jthread thread;
    };

    [[nodiscard]] std::shared_ptr<grpc::Channel> getOrCreateChannel(const std::string& endpoint);
    [[nodiscard]] framedag::cluster_manager::ClusterManager::Stub* clusterStub();
    [[nodiscard]] std::unique_ptr<framedag::webrtc_agent::WebRTCAgent::Stub> webrtcStub(const std::string& endpoint);
    [[nodiscard]] std::unique_ptr<framedag::audio_agent::AudioAgent::Stub> audioStub(const std::string& endpoint);
    [[nodiscard]] std::unique_ptr<framedag::video_agent::VideoAgent::Stub> videoStub(const std::string& endpoint);

    MediaHubConfig m_config;
    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<grpc::Channel>> m_channels;
    std::unique_ptr<framedag::cluster_manager::ClusterManager::Stub> m_clusterStub;
    bool m_registeredInCluster = false;

    std::mutex m_listenerMutex;
    std::unordered_map<std::string, std::unique_ptr<StreamListener>> m_listeners;
    std::atomic<bool> m_stopping{false};
};

} // namespace framedag_media_hub

#endif // FRAMEDAG_MEDIA_HUB_MEDIA_AGENT_BRIDGE_H_

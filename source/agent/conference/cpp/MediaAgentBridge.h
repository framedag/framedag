// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_CONFERENCE_MEDIA_AGENT_BRIDGE_H_
#define OWT_CONFERENCE_MEDIA_AGENT_BRIDGE_H_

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

#include "ConferenceAgentConfig.h"
#include "audio_agent.grpc.pb.h"
#include "cluster_manager.grpc.pb.h"
#include "video_agent.grpc.pb.h"
#include "webrtc_agent.grpc.pb.h"

namespace owt_conference {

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
        std::function<void(const std::string& endpoint, const owt::ProgressNotification& notif)>;

    explicit MediaAgentBridge(ConferenceAgentConfig config);
    ~MediaAgentBridge();

    MediaAgentBridge(const MediaAgentBridge&) = delete;
    MediaAgentBridge& operator=(const MediaAgentBridge&) = delete;

    void stopAllListeners();

    // Cluster Manager helpers
    bool scheduleAgent(const std::string& purpose,
                       const std::string& task,
                       std::string& endpointOut,
                       std::string& errorOut);
    bool registerConferenceWorker(const std::string& roomId, std::string& errorOut);
    void sendClusterKeepAlive();
    void unregisterConferenceWorker();

    // WebRTC Agent helpers
    bool resolveWebRtcAgent(const std::string& task, std::string& endpointOut, std::string& err);
    bool createTransport(const std::string& endpoint,
                         const std::string& transportId,
                         const std::string& controller,
                         std::string& err);
    bool destroyTransport(const std::string& endpoint, const std::string& transportId);
    bool processSignaling(const std::string& endpoint,
                          const std::string& transportId,
                          const owt::webrtc_agent::SignalingMessage& sig,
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
                        const std::string& roomId,
                        const std::string& label,
                        std::string& err);
    bool deinitAudioMixer(const std::string& endpoint);
    bool audioAddInput(const std::string& endpoint,
                       const std::string& streamId,
                       const std::string& owner,
                       const std::string& codec,
                       std::string& err);
    bool audioRemoveInput(const std::string& endpoint, const std::string& streamId);
    bool audioLinkup(const std::string& endpoint,
                     const std::string& streamId,
                     const InternalTrackEndpoint& audioSrc,
                     std::string& err);
    bool audioCutoff(const std::string& endpoint, const std::string& streamId);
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
                        const std::string& roomId,
                        const std::string& label,
                        int width,
                        int height,
                        int fps,
                        std::string& err);
    bool deinitVideoMixer(const std::string& endpoint);
    bool videoAddInput(const std::string& endpoint,
                       const std::string& streamId,
                       const std::string& codec,
                       std::string& err);
    bool videoRemoveInput(const std::string& endpoint, const std::string& streamId);
    bool videoLinkup(const std::string& endpoint,
                     const std::string& streamId,
                     const InternalTrackEndpoint& videoSrc,
                     std::string& err);
    bool videoCutoff(const std::string& endpoint, const std::string& streamId);
    bool videoGenerate(const std::string& endpoint,
                       const std::string& codec,
                       int width,
                       int height,
                       int fps,
                       std::string& outStreamId,
                       std::string& err);
    bool videoDegenerate(const std::string& endpoint, const std::string& outStreamId);
    bool videoSetRegion(const std::string& endpoint,
                        const std::string& streamId,
                        const std::string& regionId,
                        std::string& err);
    bool videoSetPrimary(const std::string& endpoint,
                         const std::string& streamId,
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

private:
    struct StreamListener {
        std::unique_ptr<grpc::ClientContext> ctx;
        std::thread thread;
    };

    std::shared_ptr<grpc::Channel> getOrCreateChannel(const std::string& endpoint);
    owt::cluster_manager::ClusterManager::Stub* clusterStub();
    std::unique_ptr<owt::webrtc_agent::WebRTCAgent::Stub> webrtcStub(const std::string& endpoint);
    std::unique_ptr<owt::audio_agent::AudioAgent::Stub> audioStub(const std::string& endpoint);
    std::unique_ptr<owt::video_agent::VideoAgent::Stub> videoStub(const std::string& endpoint);

    ConferenceAgentConfig m_config;
    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<grpc::Channel>> m_channels;
    std::unique_ptr<owt::cluster_manager::ClusterManager::Stub> m_clusterStub;
    bool m_registeredInCluster = false;

    std::mutex m_listenerMutex;
    std::unordered_map<std::string, std::unique_ptr<StreamListener>> m_listeners;
    std::atomic<bool> m_stopping{false};
};

} // namespace owt_conference

#endif // OWT_CONFERENCE_MEDIA_AGENT_BRIDGE_H_

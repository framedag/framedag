// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_MEDIA_HUB_CASCADE_BRIDGE_H_
#define FRAMEDAG_MEDIA_HUB_CASCADE_BRIDGE_H_

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include <MediaFramePipeline.h>
#include <internal/InternalClient.h>
#include <internal/InternalServer.h>
#include <logger.h>

namespace framedag_media_hub {

class CascadeBridge {
    DECLARE_LOGGER();

public:
    CascadeBridge(std::string advertiseIp,
                  std::string tlsCertFile = "",
                  std::string tlsKeyFile = "",
                  std::string defaultTlsCaFile = "");
    ~CascadeBridge();

    CascadeBridge(const CascadeBridge&) = delete;
    CascadeBridge& operator=(const CascadeBridge&) = delete;
    CascadeBridge(CascadeBridge&&) = delete;
    CascadeBridge& operator=(CascadeBridge&&) = delete;

    void stopAll();

    bool startPull(const std::string& cascadeId,
                   const std::string& remoteIp,
                   uint16_t remotePort,
                   const std::string& remoteMediaStreamId,
                   const std::string& localMediaStreamId,
                   bool useTls,
                   const std::string& tlsCaFile,
                   std::string& errorOut);
    void stopPull(const std::string& cascadeId);

    // Exposes a local stream source (e.g., from a test or local relay) on the cascade InternalServer.
    bool exposeLocalSource(const std::string& mediaStreamId, framedag_base::FrameSource* source);
    void unexposeLocalSource(const std::string& mediaStreamId);

    [[nodiscard]] std::string listeningIp() const { return m_advertiseIp; }
    [[nodiscard]] uint16_t listeningPort();

private:
    class CascadeRelay final : public framedag_base::FrameDestination, public framedag_base::FrameSource {
    public:
        void setUpstream(framedag_base::FrameSource* upstream) { m_upstream = upstream; }
        void onFrame(const framedag_base::Frame& frame) override { deliverFrame(frame); }
        void onFeedback(const framedag_base::FeedbackMsg& msg) override
        {
            if (m_upstream) {
                m_upstream->onFeedback(msg);
            }
        }

    private:
        framedag_base::FrameSource* m_upstream = nullptr;
    };

    struct PullSession {
        std::string cascadeId;
        std::string localMediaStreamId;
        std::unique_ptr<CascadeRelay> relay;
        std::unique_ptr<framedag_base::InternalClient> client;
    };

    bool ensureServerStarted();

    std::string m_advertiseIp;
    std::string m_tlsCertFile;
    std::string m_tlsKeyFile;
    std::string m_defaultTlsCaFile;

    std::mutex m_mutex;
    std::unique_ptr<framedag_base::InternalServer> m_server;
    std::unordered_map<std::string, std::unique_ptr<PullSession>> m_pulls;
};

} // namespace framedag_media_hub

#endif // FRAMEDAG_MEDIA_HUB_CASCADE_BRIDGE_H_

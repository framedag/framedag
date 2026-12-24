// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_STREAMING_AGENT_SERVICE_H_
#define FRAMEDAG_STREAMING_AGENT_SERVICE_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include <grpcpp/grpcpp.h>

#include <internal/InternalClient.h>
#include <internal/InternalServer.h>
#include <logger.h>

#include "StreamingDemuxer.h"
#include "StreamingMuxer.h"
#include "streaming_agent.grpc.pb.h"

namespace framedag_streaming {

struct StreamingAgentConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50056;
    std::string internalIp = "127.0.0.1";
    uint16_t internalMinPort = 0;
    uint16_t internalMaxPort = 0;
    std::string tlsCertFile;
    std::string tlsKeyFile;
    std::string tlsCaFile;
};

class StreamingAgentService final : public framedag::streaming_agent::StreamingAgent::Service {
    DECLARE_LOGGER();

public:
    explicit StreamingAgentService(StreamingAgentConfig config = {});
    ~StreamingAgentService() override;

    StreamingAgentService(const StreamingAgentService&) = delete;
    StreamingAgentService& operator=(const StreamingAgentService&) = delete;
    StreamingAgentService(StreamingAgentService&&) = delete;
    StreamingAgentService& operator=(StreamingAgentService&&) = delete;

    void shutdown();

    grpc::Status StartStreamingOut(
        grpc::ServerContext* context,
        const framedag::streaming_agent::StreamingOutRequest* request,
        framedag::streaming_agent::StreamingSessionInfo* response) override;
    grpc::Status StopStreamingOut(
        grpc::ServerContext* context,
        const framedag::IdRequest* request,
        framedag::SimpleReply* response) override;
    grpc::Status StartStreamingIn(
        grpc::ServerContext* context,
        const framedag::streaming_agent::StreamingInAgentRequest* request,
        framedag::streaming_agent::StreamingSessionInfo* response) override;
    grpc::Status StopStreamingIn(
        grpc::ServerContext* context,
        const framedag::IdRequest* request,
        framedag::SimpleReply* response) override;
    grpc::Status GetInternalAddress(
        grpc::ServerContext* context,
        const framedag::Empty* request,
        framedag::AddressReply* response) override;
    grpc::Status ListSessions(
        grpc::ServerContext* context,
        const framedag::Empty* request,
        framedag::streaming_agent::StreamingSessionList* response) override;

private:
    struct OutSession {
        std::string id;
        std::string url;
        std::string format;
        std::string status = "active";
        bool hasAudio = false;
        bool hasVideo = false;
        bool sharedClient = false;
        std::unique_ptr<StreamingMuxer> muxer;
        std::unique_ptr<framedag_base::InternalClient> audioClient;
        std::unique_ptr<framedag_base::InternalClient> videoClient;
    };

    struct InSession {
        std::string id;
        std::string url;
        std::string status = "active";
        std::unique_ptr<StreamingDemuxer> demuxer;
    };

    framedag::streaming_agent::StreamingSessionInfo toProto(const OutSession& s) const;
    framedag::streaming_agent::StreamingSessionInfo toProto(const InSession& s) const;

    StreamingAgentConfig m_config;
    std::unique_ptr<framedag_base::InternalServer> m_internalServer;
    std::atomic<uint64_t> m_idCounter{1};
    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<OutSession>> m_outSessions;
    std::unordered_map<std::string, std::shared_ptr<InSession>> m_inSessions;
};

} // namespace framedag_streaming

#endif // FRAMEDAG_STREAMING_AGENT_SERVICE_H_

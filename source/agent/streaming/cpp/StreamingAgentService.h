// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_STREAMING_AGENT_SERVICE_H_
#define OWT_STREAMING_AGENT_SERVICE_H_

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

namespace owt_streaming {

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

class StreamingAgentService final : public owt::streaming_agent::StreamingAgent::Service {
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
        const owt::streaming_agent::StreamingOutRequest* request,
        owt::streaming_agent::StreamingSessionInfo* response) override;
    grpc::Status StopStreamingOut(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        owt::SimpleReply* response) override;
    grpc::Status StartStreamingIn(
        grpc::ServerContext* context,
        const owt::streaming_agent::StreamingInAgentRequest* request,
        owt::streaming_agent::StreamingSessionInfo* response) override;
    grpc::Status StopStreamingIn(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        owt::SimpleReply* response) override;
    grpc::Status GetInternalAddress(
        grpc::ServerContext* context,
        const owt::Empty* request,
        owt::AddressReply* response) override;
    grpc::Status ListSessions(
        grpc::ServerContext* context,
        const owt::Empty* request,
        owt::streaming_agent::StreamingSessionList* response) override;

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
        std::unique_ptr<owt_base::InternalClient> audioClient;
        std::unique_ptr<owt_base::InternalClient> videoClient;
    };

    struct InSession {
        std::string id;
        std::string url;
        std::string status = "active";
        std::unique_ptr<StreamingDemuxer> demuxer;
    };

    owt::streaming_agent::StreamingSessionInfo toProto(const OutSession& s) const;
    owt::streaming_agent::StreamingSessionInfo toProto(const InSession& s) const;

    StreamingAgentConfig m_config;
    std::unique_ptr<owt_base::InternalServer> m_internalServer;
    std::atomic<uint64_t> m_idCounter{1};
    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<OutSession>> m_outSessions;
    std::unordered_map<std::string, std::shared_ptr<InSession>> m_inSessions;
};

} // namespace owt_streaming

#endif // OWT_STREAMING_AGENT_SERVICE_H_

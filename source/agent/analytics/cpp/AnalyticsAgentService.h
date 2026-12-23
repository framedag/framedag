// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_ANALYTICS_AGENT_SERVICE_H_
#define OWT_ANALYTICS_AGENT_SERVICE_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>

#include <grpcpp/grpcpp.h>

#include <AudioCodec.h>
#include <FFmpegFrameDecoder.h>
#include <internal/InternalClient.h>
#include <logger.h>

#include "AnalyticsPlugin.h"
#include "analytics_agent.grpc.pb.h"

namespace owt_analytics {

struct AnalyticsAgentConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50057;
    std::string defaultTlsCaFile;
};

class AnalyticsAgentService final : public owt::analytics_agent::AnalyticsAgent::Service {
    DECLARE_LOGGER();

public:
    explicit AnalyticsAgentService(AnalyticsAgentConfig config = {});
    ~AnalyticsAgentService() override;

    AnalyticsAgentService(const AnalyticsAgentService&) = delete;
    AnalyticsAgentService& operator=(const AnalyticsAgentService&) = delete;
    AnalyticsAgentService(AnalyticsAgentService&&) = delete;
    AnalyticsAgentService& operator=(AnalyticsAgentService&&) = delete;

    void shutdown();

    grpc::Status StartAnalysis(
        grpc::ServerContext* context,
        const owt::analytics_agent::StartAnalysisRequest* request,
        owt::analytics_agent::AnalysisSessionInfo* response) override;
    grpc::Status StopAnalysis(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        owt::SimpleReply* response) override;
    grpc::Status ListAnalyses(
        grpc::ServerContext* context,
        const owt::Empty* request,
        owt::analytics_agent::AnalysisList* response) override;
    grpc::Status ListenToEvents(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        grpc::ServerWriter<owt::analytics_agent::AnalyticsEvent>* writer) override;

private:
    struct EventQueue {
        std::string filterId; // "*" or sessionId
        std::mutex mutex;
        std::condition_variable cv;
        std::queue<owt::analytics_agent::AnalyticsEvent> items;
        bool closed = false;
    };

    struct SessionPipeline;
    struct AnalysisSession {
        std::string id;
        std::string algorithm;
        std::string status = "running";
        std::atomic<uint64_t> framesAnalyzed{0};
        std::atomic<uint64_t> eventsEmitted{0};
        bool sharedClient = false;
        std::unique_ptr<SessionPipeline> pipeline;
        std::unique_ptr<owt_base::InternalClient> audioClient;
        std::unique_ptr<owt_base::InternalClient> videoClient;
    };

    void emitEvent(const std::string& sessionId,
                   const std::string& algorithm,
                   const AnalysisResult& result);

    AnalyticsAgentConfig m_config;
    std::atomic<uint64_t> m_idCounter{1};
    std::atomic<bool> m_shuttingDown{false};

    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<AnalysisSession>> m_sessions;

    std::mutex m_eventMutex;
    std::vector<std::shared_ptr<EventQueue>> m_listeners;
};

} // namespace owt_analytics

#endif // OWT_ANALYTICS_AGENT_SERVICE_H_

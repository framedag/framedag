// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_RECORDING_AGENT_SERVICE_H_
#define OWT_RECORDING_AGENT_SERVICE_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include <grpcpp/grpcpp.h>

#include <MediaRecorder.h>
#include <internal/InternalClient.h>
#include <logger.h>

#include "recording_agent.grpc.pb.h"

namespace owt_recording {

struct RecordingAgentConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50055;
    std::string defaultOutputDir = "/tmp/owt_recordings";
    std::string defaultTlsCaFile;
};

class RecordingAgentService final : public owt::recording_agent::RecordingAgent::Service {
    DECLARE_LOGGER();

public:
    explicit RecordingAgentService(RecordingAgentConfig config = {});
    ~RecordingAgentService() override;

    RecordingAgentService(const RecordingAgentService&) = delete;
    RecordingAgentService& operator=(const RecordingAgentService&) = delete;
    RecordingAgentService(RecordingAgentService&&) = delete;
    RecordingAgentService& operator=(RecordingAgentService&&) = delete;

    void shutdown();

    grpc::Status StartRecording(
        grpc::ServerContext* context,
        const owt::recording_agent::StartRecordingRequest* request,
        owt::recording_agent::RecordingInfo* response) override;
    grpc::Status StopRecording(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        owt::recording_agent::RecordingInfo* response) override;
    grpc::Status GetRecording(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        owt::recording_agent::RecordingInfo* response) override;
    grpc::Status ListRecordings(
        grpc::ServerContext* context,
        const owt::Empty* request,
        owt::recording_agent::RecordingList* response) override;

private:
    struct RecordingSession {
        std::string id;
        std::string container;
        std::string outputPath;
        std::string status = "recording";
        bool hasAudio = false;
        bool hasVideo = false;
        uint64_t finalVideoFrames = 0;
        uint64_t finalAudioFrames = 0;
        std::unique_ptr<owt_base::MediaRecorder> recorder;
        std::unique_ptr<owt_base::InternalClient> audioClient;
        std::unique_ptr<owt_base::InternalClient> videoClient;
        bool sharedClient = false;
    };

    static owt::recording_agent::RecordingInfo toProto(const RecordingSession& session);
    std::string resolveOutputPath(const std::string& id,
                                  const std::string& container,
                                  const std::string& requestedPath) const;

    RecordingAgentConfig m_config;
    std::atomic<uint64_t> m_idCounter{1};
    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<RecordingSession>> m_sessions;
};

} // namespace owt_recording

#endif // OWT_RECORDING_AGENT_SERVICE_H_

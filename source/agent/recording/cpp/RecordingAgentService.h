// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_RECORDING_AGENT_SERVICE_H_
#define FRAMEDAG_RECORDING_AGENT_SERVICE_H_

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

namespace framedag_recording {

struct RecordingAgentConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50055;
    std::string defaultOutputDir = "/tmp/framedag_recordings";
    std::string defaultTlsCaFile;
};

class RecordingAgentService final : public framedag::recording_agent::RecordingAgent::Service {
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
        const framedag::recording_agent::StartRecordingRequest* request,
        framedag::recording_agent::RecordingInfo* response) override;
    grpc::Status StopRecording(
        grpc::ServerContext* context,
        const framedag::IdRequest* request,
        framedag::recording_agent::RecordingInfo* response) override;
    grpc::Status GetRecording(
        grpc::ServerContext* context,
        const framedag::IdRequest* request,
        framedag::recording_agent::RecordingInfo* response) override;
    grpc::Status ListRecordings(
        grpc::ServerContext* context,
        const framedag::Empty* request,
        framedag::recording_agent::RecordingList* response) override;

private:
    struct RecordingSession {
        std::string id;
        std::string container;
        std::string outputPath;
        std::string metadataPath;
        std::string status = "recording";
        int64_t startedAtMs = 0;
        int64_t stoppedAtMs = 0;
        bool hasAudio = false;
        bool hasVideo = false;
        uint64_t finalVideoFrames = 0;
        uint64_t finalAudioFrames = 0;
        std::unique_ptr<framedag_base::MediaRecorder> recorder;
        std::unique_ptr<framedag_base::InternalClient> audioClient;
        std::unique_ptr<framedag_base::InternalClient> videoClient;
        bool sharedClient = false;
    };

    static framedag::recording_agent::RecordingInfo toProto(const RecordingSession& session);
    std::string resolveOutputPath(const std::string& id,
                                  const std::string& container,
                                  const std::string& requestedPath) const;
    void finalizeHlsMetadata(const std::shared_ptr<RecordingSession>& session,
                             int64_t stoppedAtMs);

    RecordingAgentConfig m_config;
    std::atomic<uint64_t> m_idCounter{1};
    std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<RecordingSession>> m_sessions;
};

} // namespace framedag_recording

#endif // FRAMEDAG_RECORDING_AGENT_SERVICE_H_

// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "RecordingAgentService.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include <nlohmann/json.hpp>

#include <Metrics.h>

namespace framedag_recording {

DEFINE_LOGGER(RecordingAgentService, "framedag.RecordingAgentService");

namespace {

class NoopClientListener final : public framedag_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

NoopClientListener g_noopListener;

std::string normalizeContainer(const std::string& raw, const std::string& path)
{
    std::string c = raw;
    std::transform(c.begin(), c.end(), c.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (c == "mp4" || c == "m4v") return "mp4";
    if (c == "webm") return "webm";
    if (c == "mkv" || c == "matroska") return "mkv";
    if (c == "hls" || c == "m3u8") return "hls";

    const size_t dot = path.rfind('.');
    if (dot != std::string::npos) {
        std::string ext = path.substr(dot + 1);
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (ext == "mp4" || ext == "m4v") return "mp4";
        if (ext == "webm") return "webm";
        if (ext == "m3u8") return "hls";
    }
    return "mkv";
}

int64_t nowEpochMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool sameSource(const framedag::recording_agent::InternalSource& a,
                const framedag::recording_agent::InternalSource& b)
{
    return a.id() == b.id() && a.ip() == b.ip() && a.port() == b.port() &&
           a.usetls() == b.usetls();
}

} // namespace

RecordingAgentService::RecordingAgentService(RecordingAgentConfig config)
    : m_config(std::move(config))
{
    ELOG_INFO("RecordingAgentService initialized (outputDir=%s)",
              m_config.defaultOutputDir.c_str());
}

RecordingAgentService::~RecordingAgentService()
{
    shutdown();
}

void RecordingAgentService::shutdown()
{
    std::vector<std::shared_ptr<RecordingSession>> toStop;
    {
        std::scoped_lock lock(m_mutex);
        for (auto& [id, sess] : m_sessions) {
            if (sess->status == "recording") {
                sess->status = "stopped";
                toStop.push_back(sess);
            }
        }
    }
    for (auto& sess : toStop) {
        const int64_t stoppedAtMs = nowEpochMs();
        if (sess->audioClient && sess->recorder) {
            sess->audioClient->removeAudioDestination(sess->recorder.get());
            if (sess->sharedClient) {
                sess->audioClient->removeVideoDestination(sess->recorder.get());
            }
        }
        if (sess->videoClient && !sess->sharedClient && sess->recorder) {
            sess->videoClient->removeVideoDestination(sess->recorder.get());
        }
        sess->audioClient.reset();
        sess->videoClient.reset();
        if (sess->recorder) {
            sess->recorder->stop();
            sess->finalVideoFrames = sess->recorder->videoFramesWritten();
            sess->finalAudioFrames = sess->recorder->audioFramesWritten();
        }
        sess->stoppedAtMs = stoppedAtMs;
        finalizeHlsMetadata(sess, stoppedAtMs);
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_recording_sessions_active", -1.0, "Active server-side recording sessions");
    }
}

std::string RecordingAgentService::resolveOutputPath(const std::string& id,
                                                     const std::string& container,
                                                     const std::string& requestedPath) const
{
    if (container == "hls") {
        std::filesystem::path playlistPath;
        std::error_code ec;
        if (!requestedPath.empty()) {
            std::filesystem::path p(requestedPath);
            if (p.extension() == ".m3u8") {
                playlistPath = p;
            } else {
                playlistPath = p / "index.m3u8";
            }
        } else {
            playlistPath = std::filesystem::path(m_config.defaultOutputDir) / id / "index.m3u8";
        }
        std::filesystem::create_directories(playlistPath.parent_path(), ec);
        return playlistPath.string();
    }
    if (!requestedPath.empty()) {
        std::filesystem::path p(requestedPath);
        if (p.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(p.parent_path(), ec);
        }
        return requestedPath;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_config.defaultOutputDir, ec);
    const std::string ext = (container == "mp4") ? ".mp4" : (container == "webm" ? ".webm" : ".mkv");
    return (std::filesystem::path(m_config.defaultOutputDir) / (id + ext)).string();
}

void RecordingAgentService::finalizeHlsMetadata(const std::shared_ptr<RecordingSession>& session,
                                                int64_t stoppedAtMs)
{
    if (!session || session->container != "hls" || session->metadataPath.empty()) {
        return;
    }

    nlohmann::json segments = nlohmann::json::array();
    int64_t durationMs = 0;
    double pendingDurationSec = 0.0;
    int seq = 0;
    std::ifstream in(session->outputPath);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.rfind("#EXTINF:", 0) == 0) {
            const std::string value = line.substr(8);
            const size_t comma = value.find(',');
            try {
                pendingDurationSec = std::stod(comma == std::string::npos ? value : value.substr(0, comma));
            } catch (...) {
                pendingDurationSec = 0.0;
            }
            continue;
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const int64_t segmentDurationMs =
            static_cast<int64_t>(std::llround(pendingDurationSec * 1000.0));
        segments.push_back({
            {"index", seq},
            {"file", line},
            {"startMs", durationMs},
            {"durationMs", segmentDurationMs},
            {"startedAtMs", session->startedAtMs + durationMs},
        });
        durationMs += segmentDurationMs;
        pendingDurationSec = 0.0;
        ++seq;
    }

    if (durationMs <= 0 && session->startedAtMs > 0 && stoppedAtMs >= session->startedAtMs) {
        durationMs = stoppedAtMs - session->startedAtMs;
    }

    nlohmann::json meta = {
        {"id", session->id},
        {"container", session->container},
        {"playlist", session->outputPath},
        {"initSegment", "init.mp4"},
        {"startedAtMs", session->startedAtMs},
        {"stoppedAtMs", stoppedAtMs},
        {"durationMs", durationMs},
        {"videoFrames", session->finalVideoFrames},
        {"audioFrames", session->finalAudioFrames},
        {"segments", std::move(segments)},
    };

    const std::filesystem::path metaPath(session->metadataPath);
    const std::string tmpPath = session->metadataPath + ".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            ELOG_WARN("Failed to open HLS metadata file %s for writing", tmpPath.c_str());
            return;
        }
        out << meta.dump(2);
        if (!out.good()) {
            ELOG_WARN("Failed to write HLS metadata file %s", tmpPath.c_str());
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmpPath, metaPath, ec);
    if (ec) {
        std::filesystem::remove(metaPath, ec);
        ec.clear();
        std::filesystem::rename(tmpPath, metaPath, ec);
    }
    if (ec) {
        ELOG_WARN("Failed to finalize HLS metadata file %s: %s",
                  session->metadataPath.c_str(), ec.message().c_str());
    }
}

framedag::recording_agent::RecordingInfo RecordingAgentService::toProto(const RecordingSession& session)
{
    framedag::recording_agent::RecordingInfo info;
    info.set_id(session.id);
    info.set_status(session.status);
    info.set_container(session.container);
    info.set_outputpath(session.outputPath);
    if (!session.metadataPath.empty()) {
        info.set_metadatapath(session.metadataPath);
    }
    if (session.recorder && session.status == "recording") {
        info.set_videoframes(session.recorder->videoFramesWritten());
        info.set_audioframes(session.recorder->audioFramesWritten());
    } else {
        info.set_videoframes(session.finalVideoFrames);
        info.set_audioframes(session.finalAudioFrames);
    }
    return info;
}

grpc::Status RecordingAgentService::StartRecording(
    grpc::ServerContext* /*context*/,
    const framedag::recording_agent::StartRecordingRequest* request,
    framedag::recording_agent::RecordingInfo* response)
{
    const bool hasAudio = request->has_audiosource() && !request->audiosource().id().empty() &&
                          request->audiosource().port() > 0;
    const bool hasVideo = request->has_videosource() && !request->videosource().id().empty() &&
                          request->videosource().port() > 0;
    if (!hasAudio && !hasVideo) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "At least one of audioSource or videoSource is required");
    }

    const std::string id = request->id().empty()
                               ? ("rec_" + std::to_string(m_idCounter.fetch_add(1)))
                               : request->id();

    {
        std::scoped_lock lock(m_mutex);
        auto it = m_sessions.find(id);
        if (it != m_sessions.end() && it->second->status == "recording") {
            return grpc::Status(grpc::StatusCode::ALREADY_EXISTS, "Recording session already exists");
        }
    }

    const std::string container = normalizeContainer(request->container(), request->outputpath());
    const std::string outputPath = resolveOutputPath(id, container, request->outputpath());

    framedag_base::MediaRecorder::Config recCfg;
    recCfg.outputPath = outputPath;
    recCfg.container = (container == "mkv") ? "matroska" : container;
    recCfg.recordAudio = hasAudio;
    recCfg.recordVideo = hasVideo;
    recCfg.hlsSegmentDurationSec =
        request->segmentdurationsec() > 0 ? std::min(request->segmentdurationsec(), 30) : 4;

    auto session = std::make_shared<RecordingSession>();
    session->id = id;
    session->container = container;
    session->outputPath = outputPath;
    if (container == "hls") {
        session->metadataPath =
            (std::filesystem::path(outputPath).parent_path() / "metadata.json").string();
    }
    session->startedAtMs = nowEpochMs();
    session->hasAudio = hasAudio;
    session->hasVideo = hasVideo;
    session->recorder = std::make_unique<framedag_base::MediaRecorder>(recCfg);
    if (!session->recorder->start()) {
        return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to start MediaRecorder");
    }

    const bool shared = hasAudio && hasVideo && sameSource(request->audiosource(), request->videosource());
    session->sharedClient = shared;

    auto makeClient = [&](const framedag::recording_agent::InternalSource& src) {
        const std::string ca = src.tlscafile().empty() ? m_config.defaultTlsCaFile : src.tlscafile();
        return std::make_unique<framedag_base::InternalClient>(
            src.id(), "tcp", src.ip(), static_cast<unsigned int>(src.port()),
            &g_noopListener, src.usetls(), ca);
    };

    if (shared) {
        session->audioClient = makeClient(request->audiosource());
        session->audioClient->addAudioDestination(session->recorder.get());
        session->audioClient->addVideoDestination(session->recorder.get());
    } else {
        if (hasAudio) {
            session->audioClient = makeClient(request->audiosource());
            session->audioClient->addAudioDestination(session->recorder.get());
        }
        if (hasVideo) {
            session->videoClient = makeClient(request->videosource());
            session->videoClient->addVideoDestination(session->recorder.get());
        }
    }

    {
        std::scoped_lock lock(m_mutex);
        m_sessions[id] = session;
    }

    framedag_base::MetricsRegistry::instance().incrementCounter(
        "framedag_recording_sessions_total", 1.0, "Total server-side recording sessions started");
    framedag_base::MetricsRegistry::instance().addGauge(
        "framedag_recording_sessions_active", 1.0, "Active server-side recording sessions");

    *response = toProto(*session);
    ELOG_INFO("Started recording id=%s container=%s path=%s",
              id.c_str(), container.c_str(), outputPath.c_str());
    return grpc::Status::OK;
}

grpc::Status RecordingAgentService::StopRecording(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::recording_agent::RecordingInfo* response)
{
    std::shared_ptr<RecordingSession> session;
    bool alreadyStopped = false;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_sessions.find(request->id());
        if (it == m_sessions.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Recording session not found");
        }
        session = it->second;
        if (session->status != "recording") {
            alreadyStopped = true;
        } else {
            session->status = "stopped";
        }
    }

    if (!alreadyStopped) {
        const int64_t stoppedAtMs = nowEpochMs();
        if (session->audioClient && session->recorder) {
            session->audioClient->removeAudioDestination(session->recorder.get());
            if (session->sharedClient) {
                session->audioClient->removeVideoDestination(session->recorder.get());
            }
        }
        if (session->videoClient && !session->sharedClient && session->recorder) {
            session->videoClient->removeVideoDestination(session->recorder.get());
        }
        session->audioClient.reset();
        session->videoClient.reset();
        if (session->recorder) {
            session->recorder->stop();
            session->finalVideoFrames = session->recorder->videoFramesWritten();
            session->finalAudioFrames = session->recorder->audioFramesWritten();
        }
        session->stoppedAtMs = stoppedAtMs;
        finalizeHlsMetadata(session, stoppedAtMs);
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_recording_sessions_active", -1.0, "Active server-side recording sessions");
        ELOG_INFO("Stopped recording id=%s (video=%llu audio=%llu)",
                  session->id.c_str(),
                  static_cast<unsigned long long>(session->finalVideoFrames),
                  static_cast<unsigned long long>(session->finalAudioFrames));
    }

    *response = toProto(*session);
    return grpc::Status::OK;
}

grpc::Status RecordingAgentService::GetRecording(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::recording_agent::RecordingInfo* response)
{
    std::scoped_lock lock(m_mutex);
    auto it = m_sessions.find(request->id());
    if (it == m_sessions.end()) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "Recording session not found");
    }
    *response = toProto(*it->second);
    return grpc::Status::OK;
}

grpc::Status RecordingAgentService::ListRecordings(
    grpc::ServerContext* /*context*/,
    const framedag::Empty* /*request*/,
    framedag::recording_agent::RecordingList* response)
{
    std::scoped_lock lock(m_mutex);
    for (const auto& [id, sess] : m_sessions) {
        (void)id;
        *response->add_recordings() = toProto(*sess);
    }
    return grpc::Status::OK;
}

} // namespace framedag_recording

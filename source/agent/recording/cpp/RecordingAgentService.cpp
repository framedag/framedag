// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "RecordingAgentService.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <vector>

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

    const size_t dot = path.rfind('.');
    if (dot != std::string::npos) {
        std::string ext = path.substr(dot + 1);
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (ext == "mp4" || ext == "m4v") return "mp4";
        if (ext == "webm") return "webm";
    }
    return "mkv";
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
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_recording_sessions_active", -1.0, "Active server-side recording sessions");
    }
}

std::string RecordingAgentService::resolveOutputPath(const std::string& id,
                                                     const std::string& container,
                                                     const std::string& requestedPath) const
{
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

framedag::recording_agent::RecordingInfo RecordingAgentService::toProto(const RecordingSession& session)
{
    framedag::recording_agent::RecordingInfo info;
    info.set_id(session.id);
    info.set_status(session.status);
    info.set_container(session.container);
    info.set_outputpath(session.outputPath);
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

    auto session = std::make_shared<RecordingSession>();
    session->id = id;
    session->container = container;
    session->outputPath = outputPath;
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

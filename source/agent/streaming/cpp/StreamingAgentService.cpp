// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "StreamingAgentService.h"

#include <vector>

#include <Metrics.h>

namespace framedag_streaming {

DEFINE_LOGGER(StreamingAgentService, "framedag.StreamingAgentService");

namespace {

class NoopClientListener final : public framedag_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

class NoopServerListener final : public framedag_base::InternalServer::Listener {
public:
    void onConnected(const std::string&) override {}
    void onDisconnected(const std::string&) override {}
};

NoopClientListener g_noopClientListener;
NoopServerListener g_noopServerListener;

bool sameSource(const framedag::streaming_agent::InternalSource& a,
                const framedag::streaming_agent::InternalSource& b)
{
    return a.id() == b.id() && a.ip() == b.ip() && a.port() == b.port() &&
           a.usetls() == b.usetls();
}

} // namespace

StreamingAgentService::StreamingAgentService(StreamingAgentConfig config)
    : m_config(std::move(config))
{
    if (!m_config.tlsCertFile.empty() && !m_config.tlsKeyFile.empty()) {
        m_internalServer = std::make_unique<framedag_base::InternalServer>(
            "tcp", m_config.internalMinPort, m_config.internalMaxPort,
            &g_noopServerListener, m_config.tlsCertFile, m_config.tlsKeyFile);
    } else {
        m_internalServer = std::make_unique<framedag_base::InternalServer>(
            "tcp", m_config.internalMinPort, m_config.internalMaxPort, &g_noopServerListener);
    }
    ELOG_INFO("StreamingAgentService started (internal port=%u)",
              m_internalServer->getListeningPort());
}

StreamingAgentService::~StreamingAgentService()
{
    shutdown();
}

void StreamingAgentService::shutdown()
{
    std::vector<std::shared_ptr<OutSession>> outs;
    std::vector<std::shared_ptr<InSession>> ins;
    {
        std::scoped_lock lock(m_mutex);
        for (auto& [id, s] : m_outSessions) {
            (void)id;
            outs.push_back(s);
        }
        m_outSessions.clear();
        for (auto& [id, s] : m_inSessions) {
            (void)id;
            ins.push_back(s);
        }
        m_inSessions.clear();
    }

    for (auto& s : outs) {
        if (s->audioClient && s->muxer) {
            s->audioClient->removeAudioDestination(s->muxer.get());
            if (s->sharedClient) s->audioClient->removeVideoDestination(s->muxer.get());
        }
        if (s->videoClient && !s->sharedClient && s->muxer) {
            s->videoClient->removeVideoDestination(s->muxer.get());
        }
        s->audioClient.reset();
        s->videoClient.reset();
        if (s->muxer) s->muxer->stop();
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_streaming_out_active", -1.0, "Active streaming-out egress sessions");
    }
    for (auto& s : ins) {
        if (m_internalServer) {
            m_internalServer->removeSource(s->id);
        }
        if (s->demuxer) s->demuxer->stop();
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_streaming_in_active", -1.0, "Active streaming-in ingress sessions");
    }
}

framedag::streaming_agent::StreamingSessionInfo StreamingAgentService::toProto(const OutSession& s) const
{
    framedag::streaming_agent::StreamingSessionInfo info;
    info.set_id(s.id);
    info.set_direction("out");
    info.set_status(s.status);
    info.set_url(s.url);
    info.set_format(s.format);
    info.set_hasaudio(s.hasAudio);
    info.set_hasvideo(s.hasVideo);
    info.set_packetsprocessed(s.muxer ? s.muxer->packetsWritten() : 0);
    return info;
}

framedag::streaming_agent::StreamingSessionInfo StreamingAgentService::toProto(const InSession& s) const
{
    framedag::streaming_agent::StreamingSessionInfo info;
    info.set_id(s.id);
    info.set_direction("in");
    info.set_status(s.status);
    info.set_url(s.url);
    info.set_internalip(m_config.internalIp);
    info.set_internalport(m_internalServer ? static_cast<int32_t>(m_internalServer->getListeningPort()) : 0);
    if (s.demuxer) {
        info.set_hasaudio(s.demuxer->hasAudio());
        info.set_hasvideo(s.demuxer->hasVideo());
        info.set_audiocodec(s.demuxer->audioCodec());
        info.set_videocodec(s.demuxer->videoCodec());
        info.set_width(s.demuxer->width());
        info.set_height(s.demuxer->height());
        info.set_packetsprocessed(s.demuxer->packetsRead());
    }
    return info;
}

grpc::Status StreamingAgentService::StartStreamingOut(
    grpc::ServerContext* /*context*/,
    const framedag::streaming_agent::StreamingOutRequest* request,
    framedag::streaming_agent::StreamingSessionInfo* response)
{
    if (request->url().empty()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "url is required");
    }
    const bool hasAudio = request->has_audiosource() && !request->audiosource().id().empty() &&
                          request->audiosource().port() > 0;
    const bool hasVideo = request->has_videosource() && !request->videosource().id().empty() &&
                          request->videosource().port() > 0;
    if (!hasAudio && !hasVideo) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
                            "At least one of audioSource or videoSource is required");
    }

    const std::string id = request->id().empty()
                               ? ("sout_" + std::to_string(m_idCounter.fetch_add(1)))
                               : request->id();

    StreamingMuxer::Config cfg;
    cfg.url = request->url();
    cfg.format = request->format();
    if (request->has_hlstime()) cfg.hlsTime = request->hlstime();
    if (request->has_hlslistsize()) cfg.hlsListSize = request->hlslistsize();
    cfg.muxAudio = hasAudio;
    cfg.muxVideo = hasVideo;

    auto sess = std::make_shared<OutSession>();
    sess->id = id;
    sess->url = request->url();
    sess->hasAudio = hasAudio;
    sess->hasVideo = hasVideo;
    sess->muxer = std::make_unique<StreamingMuxer>(cfg);
    sess->format = sess->muxer->resolvedFormat();
    if (!sess->muxer->start()) {
        return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to start StreamingMuxer");
    }

    const bool shared =
        hasAudio && hasVideo && sameSource(request->audiosource(), request->videosource());
    sess->sharedClient = shared;
    auto makeClient = [&](const framedag::streaming_agent::InternalSource& src) {
        const std::string ca = src.tlscafile().empty() ? m_config.tlsCaFile : src.tlscafile();
        return std::make_unique<framedag_base::InternalClient>(
            src.id(), "tcp", src.ip(), static_cast<unsigned int>(src.port()),
            &g_noopClientListener, src.usetls(), ca);
    };

    if (shared) {
        sess->audioClient = makeClient(request->audiosource());
        sess->audioClient->addAudioDestination(sess->muxer.get());
        sess->audioClient->addVideoDestination(sess->muxer.get());
    } else {
        if (hasAudio) {
            sess->audioClient = makeClient(request->audiosource());
            sess->audioClient->addAudioDestination(sess->muxer.get());
        }
        if (hasVideo) {
            sess->videoClient = makeClient(request->videosource());
            sess->videoClient->addVideoDestination(sess->muxer.get());
        }
    }

    {
        std::scoped_lock lock(m_mutex);
        m_outSessions[id] = sess;
    }

    framedag_base::MetricsRegistry::instance().addGauge(
        "framedag_streaming_out_active", 1.0, "Active streaming-out egress sessions");
    *response = toProto(*sess);
    ELOG_INFO("Started streaming-out id=%s format=%s url=%s",
              id.c_str(), sess->format.c_str(), sess->url.c_str());
    return grpc::Status::OK;
}

grpc::Status StreamingAgentService::StopStreamingOut(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::SimpleReply* response)
{
    std::shared_ptr<OutSession> sess;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_outSessions.find(request->id());
        if (it == m_outSessions.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Streaming-out session not found");
        }
        sess = it->second;
        m_outSessions.erase(it);
    }

    if (sess->audioClient && sess->muxer) {
        sess->audioClient->removeAudioDestination(sess->muxer.get());
        if (sess->sharedClient) sess->audioClient->removeVideoDestination(sess->muxer.get());
    }
    if (sess->videoClient && !sess->sharedClient && sess->muxer) {
        sess->videoClient->removeVideoDestination(sess->muxer.get());
    }
    sess->audioClient.reset();
    sess->videoClient.reset();
    if (sess->muxer) sess->muxer->stop();
    framedag_base::MetricsRegistry::instance().addGauge(
        "framedag_streaming_out_active", -1.0, "Active streaming-out egress sessions");
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status StreamingAgentService::StartStreamingIn(
    grpc::ServerContext* /*context*/,
    const framedag::streaming_agent::StreamingInAgentRequest* request,
    framedag::streaming_agent::StreamingSessionInfo* response)
{
    if (request->url().empty()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "url is required");
    }
    const std::string id = request->id().empty()
                               ? ("sin_" + std::to_string(m_idCounter.fetch_add(1)))
                               : request->id();

    StreamingDemuxer::Config cfg;
    cfg.url = request->url();
    cfg.transportProtocol = request->transportprotocol();
    cfg.enableAudio = request->enableaudio();
    cfg.enableVideo = request->enablevideo();

    auto sess = std::make_shared<InSession>();
    sess->id = id;
    sess->url = request->url();
    sess->demuxer = std::make_unique<StreamingDemuxer>(cfg);
    if (!sess->demuxer->start()) {
        return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to start StreamingDemuxer");
    }

    m_internalServer->addSource(id, sess->demuxer.get());
    {
        std::scoped_lock lock(m_mutex);
        m_inSessions[id] = sess;
    }

    framedag_base::MetricsRegistry::instance().addGauge(
        "framedag_streaming_in_active", 1.0, "Active streaming-in ingress sessions");
    *response = toProto(*sess);
    ELOG_INFO("Started streaming-in id=%s url=%s (audio=%s video=%s %dx%d)",
              id.c_str(), sess->url.c_str(),
              response->audiocodec().c_str(), response->videocodec().c_str(),
              response->width(), response->height());
    return grpc::Status::OK;
}

grpc::Status StreamingAgentService::StopStreamingIn(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::SimpleReply* response)
{
    std::shared_ptr<InSession> sess;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_inSessions.find(request->id());
        if (it == m_inSessions.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Streaming-in session not found");
        }
        sess = it->second;
        m_inSessions.erase(it);
    }

    if (m_internalServer) {
        m_internalServer->removeSource(sess->id);
    }
    if (sess->demuxer) sess->demuxer->stop();
    framedag_base::MetricsRegistry::instance().addGauge(
        "framedag_streaming_in_active", -1.0, "Active streaming-in ingress sessions");
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status StreamingAgentService::GetInternalAddress(
    grpc::ServerContext* /*context*/,
    const framedag::Empty* /*request*/,
    framedag::AddressReply* response)
{
    response->set_ip(m_config.internalIp);
    response->set_port(m_internalServer ? static_cast<int32_t>(m_internalServer->getListeningPort()) : 0);
    return grpc::Status::OK;
}

grpc::Status StreamingAgentService::ListSessions(
    grpc::ServerContext* /*context*/,
    const framedag::Empty* /*request*/,
    framedag::streaming_agent::StreamingSessionList* response)
{
    std::scoped_lock lock(m_mutex);
    for (const auto& [id, s] : m_outSessions) {
        (void)id;
        *response->add_sessions() = toProto(*s);
    }
    for (const auto& [id, s] : m_inSessions) {
        (void)id;
        *response->add_sessions() = toProto(*s);
    }
    return grpc::Status::OK;
}

} // namespace framedag_streaming

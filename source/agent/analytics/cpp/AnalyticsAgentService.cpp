// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "AnalyticsAgentService.h"

#include <algorithm>

#include <Metrics.h>

#include "BuiltinAnalyzers.h"

namespace framedag_analytics {

DEFINE_LOGGER(AnalyticsAgentService, "framedag.AnalyticsAgentService");

using namespace std::chrono_literals;

namespace {

class NoopClientListener final : public framedag_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

NoopClientListener g_noopListener;

bool sameSource(const framedag::analytics_agent::InternalSource& a,
                const framedag::analytics_agent::InternalSource& b)
{
    return a.id() == b.id() && a.ip() == b.ip() && a.port() == b.port() &&
           a.usetls() == b.usetls();
}

} // namespace

struct AnalyticsAgentService::SessionPipeline final : public framedag_base::FrameDestination {
    struct RawVideoSink final : public framedag_base::FrameDestination {
        SessionPipeline* owner = nullptr;
        void onFrame(const framedag_base::Frame& frame) override
        {
            if (!owner || !owner->videoAnalyzer ||
                frame.format != framedag_base::FRAME_FORMAT_I420 || !frame.payload) {
                return;
            }
            const auto* raw = reinterpret_cast<const framedag_base::RawVideoFrame*>(frame.payload);
            if (!raw || !raw->buffer) {
                return;
            }
            owner->session->framesAnalyzed.fetch_add(1, std::memory_order_relaxed);
            framedag_base::MetricsRegistry::instance().incrementCounter(
                "framedag_analytics_frames_processed_total", 1.0, "Total frames analyzed");
            if (auto res = owner->videoAnalyzer->analyze(*raw->buffer, raw->timestamp)) {
                owner->session->eventsEmitted.fetch_add(1, std::memory_order_relaxed);
                owner->service->emitEvent(owner->session->id, owner->session->algorithm, *res);
            }
        }
    };

    AnalyticsAgentService* service = nullptr;
    AnalysisSession* session = nullptr;
    std::unique_ptr<IVideoAnalyzer> videoAnalyzer;
    std::unique_ptr<IAudioAnalyzer> audioAnalyzer;
    std::unique_ptr<framedag_base::FFmpegFrameDecoder> videoDecoder;
    framedag_base::FrameFormat videoDecoderFormat = framedag_base::FRAME_FORMAT_UNKNOWN;
    std::unique_ptr<framedag_audio::AudioDecoder> audioDecoder;
    RawVideoSink rawSink;
    std::mutex mutex;

    SessionPipeline(AnalyticsAgentService* svc, AnalysisSession* sess)
        : service(svc), session(sess)
    {
        rawSink.owner = this;
    }

    ~SessionPipeline() override
    {
        if (videoDecoder) {
            videoDecoder->removeVideoDestination(&rawSink);
        }
    }

    void onFrame(const framedag_base::Frame& frame) override
    {
        if (!frame.payload || frame.length == 0) {
            return;
        }
        std::scoped_lock lock(mutex);

        // Video frames
        if (videoAnalyzer &&
            (frame.format == framedag_base::FRAME_FORMAT_I420 ||
             frame.format == framedag_base::FRAME_FORMAT_VP8 ||
             frame.format == framedag_base::FRAME_FORMAT_VP9 ||
             frame.format == framedag_base::FRAME_FORMAT_H264 ||
             frame.format == framedag_base::FRAME_FORMAT_H265 ||
             frame.format == framedag_base::FRAME_FORMAT_AV1)) {
            if (frame.format == framedag_base::FRAME_FORMAT_I420) {
                rawSink.onFrame(frame);
                return;
            }
            if (!videoDecoder || videoDecoderFormat != frame.format) {
                if (videoDecoder) {
                    videoDecoder->removeVideoDestination(&rawSink);
                    videoDecoder.reset();
                }
                auto dec = std::make_unique<framedag_base::FFmpegFrameDecoder>();
                if (dec->init(frame.format)) {
                    dec->addVideoDestination(&rawSink);
                    videoDecoder = std::move(dec);
                    videoDecoderFormat = frame.format;
                }
            }
            if (videoDecoder) {
                videoDecoder->onFrame(frame);
            }
            return;
        }

        // Audio frames
        if (audioAnalyzer &&
            (frame.format == framedag_base::FRAME_FORMAT_OPUS ||
             frame.format == framedag_base::FRAME_FORMAT_PCMU ||
             frame.format == framedag_base::FRAME_FORMAT_PCMA ||
             frame.format == framedag_base::FRAME_FORMAT_PCM_48000_2)) {
            std::vector<int16_t> pcm;
            if (frame.format == framedag_base::FRAME_FORMAT_PCM_48000_2) {
                const size_t nSamples = frame.length / sizeof(int16_t);
                pcm.resize(nSamples);
                std::copy_n(reinterpret_cast<const int16_t*>(frame.payload), nSamples, pcm.data());
            } else {
                if (!audioDecoder || audioDecoder->format() != frame.format) {
                    auto dec = std::make_unique<framedag_audio::AudioDecoder>();
                    const int sr = frame.additionalInfo.audio.sampleRate
                                       ? static_cast<int>(frame.additionalInfo.audio.sampleRate)
                                       : (frame.format == framedag_base::FRAME_FORMAT_OPUS ? 48000 : 8000);
                    const int ch = frame.additionalInfo.audio.channels
                                       ? static_cast<int>(frame.additionalInfo.audio.channels)
                                       : (frame.format == framedag_base::FRAME_FORMAT_OPUS ? 2 : 1);
                    if (dec->init(frame.format, sr, ch)) {
                        audioDecoder = std::move(dec);
                    }
                }
                if (!audioDecoder || !audioDecoder->decode(frame.payload, frame.length, pcm)) {
                    return;
                }
            }
            if (pcm.size() >= 2) {
                const size_t spc = pcm.size() / 2;
                session->framesAnalyzed.fetch_add(1, std::memory_order_relaxed);
                framedag_base::MetricsRegistry::instance().incrementCounter(
                    "framedag_analytics_frames_processed_total", 1.0, "Total frames analyzed");
                if (auto res = audioAnalyzer->analyze(pcm.data(), spc, frame.timeStamp)) {
                    session->eventsEmitted.fetch_add(1, std::memory_order_relaxed);
                    service->emitEvent(session->id, session->algorithm, *res);
                }
            }
        }
    }
};

AnalyticsAgentService::AnalyticsAgentService(AnalyticsAgentConfig config)
    : m_config(std::move(config))
{
    registerBuiltinAnalyzers();
    ELOG_INFO("AnalyticsAgentService initialized");
}

AnalyticsAgentService::~AnalyticsAgentService()
{
    shutdown();
}

void AnalyticsAgentService::shutdown()
{
    m_shuttingDown.store(true, std::memory_order_release);
    {
        std::scoped_lock lock(m_eventMutex);
        for (auto& q : m_listeners) {
            std::scoped_lock qlock(q->mutex);
            q->closed = true;
            q->cv.notify_all();
        }
    }

    std::vector<std::shared_ptr<AnalysisSession>> toStop;
    {
        std::scoped_lock lock(m_mutex);
        for (auto& [id, sess] : m_sessions) {
            (void)id;
            toStop.push_back(sess);
        }
        m_sessions.clear();
    }
    for (auto& sess : toStop) {
        if (sess->audioClient && sess->pipeline) {
            sess->audioClient->removeAudioDestination(sess->pipeline.get());
            if (sess->sharedClient) sess->audioClient->removeVideoDestination(sess->pipeline.get());
        }
        if (sess->videoClient && !sess->sharedClient && sess->pipeline) {
            sess->videoClient->removeVideoDestination(sess->pipeline.get());
        }
        sess->audioClient.reset();
        sess->videoClient.reset();
        sess->pipeline.reset();
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_analytics_sessions_active", -1.0, "Active analytics sessions");
    }
}

void AnalyticsAgentService::emitEvent(const std::string& sessionId,
                                      const std::string& algorithm,
                                      const AnalysisResult& result)
{
    framedag::analytics_agent::AnalyticsEvent ev;
    ev.set_sessionid(sessionId);
    ev.set_algorithm(algorithm);
    ev.set_kind(result.kind);
    ev.set_timestampms(result.timestampMs);
    ev.set_payloadjson(result.payloadJson);

    framedag_base::MetricsRegistry::instance().incrementCounter(
        "framedag_analytics_events_emitted_total", 1.0, "Total analytics events emitted");

    std::scoped_lock lock(m_eventMutex);
    for (auto& q : m_listeners) {
        if (q->filterId == "*" || q->filterId == sessionId) {
            std::scoped_lock qlock(q->mutex);
            q->items.push(ev);
            q->cv.notify_one();
        }
    }
}

grpc::Status AnalyticsAgentService::StartAnalysis(
    grpc::ServerContext* /*context*/,
    const framedag::analytics_agent::StartAnalysisRequest* request,
    framedag::analytics_agent::AnalysisSessionInfo* response)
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
                               ? ("ana_" + std::to_string(m_idCounter.fetch_add(1)))
                               : request->id();
    const std::string algo = request->algorithm().empty()
                                 ? (hasVideo ? "motion" : "audio-energy")
                                 : request->algorithm();

    auto sess = std::make_shared<AnalysisSession>();
    sess->id = id;
    sess->algorithm = algo;
    sess->pipeline = std::make_unique<SessionPipeline>(this, sess.get());

    auto& reg = AnalyticsPluginRegistry::instance();
    if (algo == "both" || algo == "motion+audio") {
        if (hasVideo) sess->pipeline->videoAnalyzer = reg.createVideoAnalyzer("motion");
        if (hasAudio) sess->pipeline->audioAnalyzer = reg.createAudioAnalyzer("audio-energy");
    } else {
        if (hasVideo) sess->pipeline->videoAnalyzer = reg.createVideoAnalyzer(algo);
        if (hasAudio) sess->pipeline->audioAnalyzer = reg.createAudioAnalyzer(algo);
    }

    if (sess->pipeline->videoAnalyzer) {
        sess->pipeline->videoAnalyzer->configure(request->configjson());
    }
    if (sess->pipeline->audioAnalyzer) {
        sess->pipeline->audioAnalyzer->configure(request->configjson());
    }
    if (!sess->pipeline->videoAnalyzer && !sess->pipeline->audioAnalyzer) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "Unknown analytics algorithm: " + algo);
    }

    const bool shared =
        hasAudio && hasVideo && sameSource(request->audiosource(), request->videosource());
    sess->sharedClient = shared;
    auto makeClient = [&](const framedag::analytics_agent::InternalSource& src) {
        const std::string ca = src.tlscafile().empty() ? m_config.defaultTlsCaFile : src.tlscafile();
        return std::make_unique<framedag_base::InternalClient>(
            src.id(), "tcp", src.ip(), static_cast<unsigned int>(src.port()),
            &g_noopListener, src.usetls(), ca);
    };

    if (shared) {
        sess->audioClient = makeClient(request->audiosource());
        sess->audioClient->addAudioDestination(sess->pipeline.get());
        sess->audioClient->addVideoDestination(sess->pipeline.get());
    } else {
        if (hasAudio) {
            sess->audioClient = makeClient(request->audiosource());
            sess->audioClient->addAudioDestination(sess->pipeline.get());
        }
        if (hasVideo) {
            sess->videoClient = makeClient(request->videosource());
            sess->videoClient->addVideoDestination(sess->pipeline.get());
        }
    }

    {
        std::scoped_lock lock(m_mutex);
        m_sessions[id] = sess;
    }

    framedag_base::MetricsRegistry::instance().addGauge(
        "framedag_analytics_sessions_active", 1.0, "Active analytics sessions");

    response->set_id(id);
    response->set_algorithm(algo);
    response->set_status("running");
    response->set_framesanalyzed(0);
    response->set_eventsemitted(0);
    return grpc::Status::OK;
}

grpc::Status AnalyticsAgentService::StopAnalysis(
    grpc::ServerContext* /*context*/,
    const framedag::IdRequest* request,
    framedag::SimpleReply* response)
{
    std::shared_ptr<AnalysisSession> sess;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_sessions.find(request->id());
        if (it == m_sessions.end()) {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Analysis session not found");
        }
        sess = it->second;
        m_sessions.erase(it);
    }

    if (sess->audioClient && sess->pipeline) {
        sess->audioClient->removeAudioDestination(sess->pipeline.get());
        if (sess->sharedClient) sess->audioClient->removeVideoDestination(sess->pipeline.get());
    }
    if (sess->videoClient && !sess->sharedClient && sess->pipeline) {
        sess->videoClient->removeVideoDestination(sess->pipeline.get());
    }
    sess->audioClient.reset();
    sess->videoClient.reset();
    sess->pipeline.reset();

    framedag_base::MetricsRegistry::instance().addGauge(
        "framedag_analytics_sessions_active", -1.0, "Active analytics sessions");
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status AnalyticsAgentService::ListAnalyses(
    grpc::ServerContext* /*context*/,
    const framedag::Empty* /*request*/,
    framedag::analytics_agent::AnalysisList* response)
{
    std::scoped_lock lock(m_mutex);
    for (const auto& [id, sess] : m_sessions) {
        (void)id;
        auto* info = response->add_sessions();
        info->set_id(sess->id);
        info->set_algorithm(sess->algorithm);
        info->set_status(sess->status);
        info->set_framesanalyzed(sess->framesAnalyzed.load(std::memory_order_relaxed));
        info->set_eventsemitted(sess->eventsEmitted.load(std::memory_order_relaxed));
    }
    return grpc::Status::OK;
}

grpc::Status AnalyticsAgentService::ListenToEvents(
    grpc::ServerContext* context,
    const framedag::IdRequest* request,
    grpc::ServerWriter<framedag::analytics_agent::AnalyticsEvent>* writer)
{
    auto q = std::make_shared<EventQueue>();
    q->filterId = request->id().empty() ? "*" : request->id();
    {
        std::scoped_lock lock(m_eventMutex);
        if (m_shuttingDown.load(std::memory_order_acquire)) {
            return grpc::Status::OK;
        }
        m_listeners.push_back(q);
    }

    while (!context->IsCancelled()) {
        framedag::analytics_agent::AnalyticsEvent ev;
        bool hasItem = false;
        {
            std::unique_lock<std::mutex> qlock(q->mutex);
            q->cv.wait_for(qlock, 50ms, [&] {
                return q->closed || !q->items.empty() || context->IsCancelled();
            });
            if (q->closed && q->items.empty()) {
                break;
            }
            if (!q->items.empty()) {
                ev = std::move(q->items.front());
                q->items.pop();
                hasItem = true;
            }
        }
        if (hasItem && !writer->Write(ev)) {
            break;
        }
    }

    {
        std::scoped_lock lock(m_eventMutex);
        std::erase(m_listeners, q);
    }
    return grpc::Status::OK;
}

} // namespace framedag_analytics

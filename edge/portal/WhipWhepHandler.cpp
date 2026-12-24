// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "WhipWhepHandler.h"

#include <chrono>
#include <condition_variable>
#include <string_view>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <nlohmann/json.hpp>

#include <Metrics.h>

#include "PortalServer.h"

namespace framedag_portal {

namespace http = framedag_net::http;
using json = nlohmann::json;

namespace {

using namespace std::chrono_literals;

template <typename Fn>
void forEachLine(std::string_view text, Fn&& fn)
{
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        const size_t end = nl == std::string_view::npos ? text.size() : nl;
        std::string_view line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        fn(line);
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }
}

std::string stripQuery(std::string_view target, std::string& queryOut)
{
    const size_t q = target.find('?');
    if (q == std::string_view::npos) {
        queryOut.clear();
        return std::string(target);
    }
    queryOut = std::string(target.substr(q + 1));
    return std::string(target.substr(0, q));
}

std::string getQueryParam(std::string_view query, std::string_view key)
{
    size_t pos = 0;
    while (pos < query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string_view pair =
            query.substr(pos, amp == std::string_view::npos ? std::string_view::npos : amp - pos);
        const size_t eq = pair.find('=');
        if (eq != std::string_view::npos && pair.substr(0, eq) == key) {
            return std::string(pair.substr(eq + 1));
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }
    return {};
}

struct ParsedOfferMedia {
    bool hasAudio = false;
    bool hasVideo = false;
    std::string audioMid = "0";
    std::string videoMid = "1";
};

ParsedOfferMedia parseOfferMedia(std::string_view sdp)
{
    ParsedOfferMedia out;
    std::string_view curKind;
    forEachLine(sdp, [&](std::string_view line) {
        if (line.starts_with("m=audio")) {
            out.hasAudio = true;
            curKind = "audio";
        } else if (line.starts_with("m=video")) {
            out.hasVideo = true;
            curKind = "video";
        } else if (line.starts_with("a=mid:")) {
            const std::string mid(line.substr(6));
            if (curKind == "audio") out.audioMid = mid;
            else if (curKind == "video") out.videoMid = mid;
        }
    });
    if (!out.hasAudio && !out.hasVideo) {
        out.hasVideo = true;
    }
    return out;
}

std::string extractBearerToken(const WhipWhepHandler::HttpRequest& req)
{
    auto it = req.find(http::field::authorization);
    if (it == req.end()) {
        return {};
    }
    const std::string_view val(it->second);
    if (val.size() > 7 && (val.starts_with("Bearer ") || val.starts_with("bearer "))) {
        return std::string(val.substr(7));
    }
    return {};
}

struct AnswerWaiter {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    std::string sdp;
    grpc::ClientContext ctx;
    std::jthread thread;

    void start(std::shared_ptr<grpc::Channel> ch, const std::string& endpointId)
    {
        thread = std::jthread([this, ch = std::move(ch), endpointId] {
            auto stub = framedag::media_hub::MediaHub::NewStub(ch);
            framedag::IdRequest req;
            req.set_id(endpointId);
            auto reader = stub->ListenToNotifications(&ctx, req);
            framedag::media_hub::SignalingNotification notif;
            while (reader->Read(&notif)) {
                if (notif.name() == "soac") {
                    auto j = json::parse(notif.data(), nullptr, false);
                    if (!j.is_discarded() && j.contains("signaling") && j["signaling"].is_object()) {
                        const auto& sig = j["signaling"];
                        if (sig.value("type", "") == "answer" && sig.contains("sdp") &&
                            sig["sdp"].is_string()) {
                            std::scoped_lock lock(mutex);
                            sdp = sig["sdp"].get<std::string>();
                            done = true;
                            cv.notify_all();
                            break;
                        }
                    }
                }
            }
            reader->Finish();
        });
    }

    std::string wait(std::chrono::milliseconds timeout)
    {
        std::string result;
        {
            std::unique_lock<std::mutex> lock(mutex);
            cv.wait_for(lock, timeout, [&] { return done; });
            result = sdp;
        }
        ctx.TryCancel();
        if (thread.joinable()) {
            thread.join();
        }
        return result;
    }

    ~AnswerWaiter()
    {
        ctx.TryCancel();
        if (thread.joinable()) {
            thread.join();
        }
    }
};

} // namespace

WhipWhepHandler::WhipWhepHandler(PortalServer* server)
    : m_server(server)
{
}

bool WhipWhepHandler::isWhipWhepTarget(std::string_view target)
{
    return target == "/whip" || target.starts_with("/whip/") ||
           target.starts_with("/whip?") ||
           target == "/whep" || target.starts_with("/whep/") ||
           target.starts_with("/whep?");
}

void WhipWhepHandler::applyCorsHeaders(HttpResponse& res)
{
    res.set(http::field::access_control_allow_origin, "*");
    res.set(http::field::access_control_allow_methods, "POST, PATCH, DELETE, OPTIONS");
    res.set(http::field::access_control_allow_headers,
            "Content-Type, Authorization, If-Match");
    res.set(http::field::access_control_expose_headers, "Location, ETag, Link");
}

WhipWhepHandler::HttpResponse WhipWhepHandler::optionsResponse(unsigned version)
{
    HttpResponse res{http::status::no_content, version};
    applyCorsHeaders(res);
    res.prepare_payload();
    return res;
}

WhipWhepHandler::HttpResponse WhipWhepHandler::makeError(framedag_net::http::Status status,
                                                         const std::string& message,
                                                         unsigned version)
{
    HttpResponse res{status, version};
    res.set(http::field::content_type, "application/json");
    applyCorsHeaders(res);
    res.body() = json{{"error", message}}.dump();
    res.prepare_payload();
    return res;
}

WhipWhepHandler::HttpResponse WhipWhepHandler::handleRequest(const HttpRequest& req)
{
    if (req.method() == http::verb::options) {
        return optionsResponse(req.version());
    }

    std::string query;
    const std::string path = stripQuery(std::string(req.target()), query);

    if (req.method() == http::verb::post) {
        if (path == "/whip") {
            return handlePostWhip(req, "", query);
        }
        if (path.starts_with("/whip/") && !path.starts_with("/whip/resource/")) {
            return handlePostWhip(req, path.substr(6), query);
        }
        if (path == "/whep") {
            return handlePostWhep(req, "", query);
        }
        if (path.starts_with("/whep/") && !path.starts_with("/whep/resource/")) {
            return handlePostWhep(req, path.substr(6), query);
        }
    } else if (req.method() == http::verb::patch) {
        if (path.starts_with("/whip/resource/")) {
            return handlePatchResource(req, true, path.substr(15));
        }
        if (path.starts_with("/whep/resource/")) {
            return handlePatchResource(req, false, path.substr(15));
        }
    } else if (req.method() == http::verb::delete_) {
        if (path.starts_with("/whip/resource/")) {
            return handleDeleteResource(req, true, path.substr(15));
        }
        if (path.starts_with("/whep/resource/")) {
            return handleDeleteResource(req, false, path.substr(15));
        }
    }

    return makeError(http::status::not_found, "WHIP/WHEP endpoint not found", req.version());
}

WhipWhepHandler::HttpResponse WhipWhepHandler::handlePostWhip(const HttpRequest& req,
                                                              const std::string& pathMediaSession,
                                                              const std::string& query)
{
    if (req.body().empty()) {
        return makeError(http::status::bad_request, "Empty SDP offer", req.version());
    }

    std::string sessionId = pathMediaSession.empty() ? getQueryParam(query, "session") : pathMediaSession;
    std::string user = "whip-publisher";
    std::string role = "presenter";
    std::string err;

    const std::string token = extractBearerToken(req);
    if (!token.empty()) {
        if (!m_server->verifyToken(token, sessionId, user, role, err)) {
            return makeError(http::status::unauthorized, err, req.version());
        }
    }
    if (sessionId.empty()) {
        return makeError(http::status::bad_request, "sessionId or Bearer token is required", req.version());
    }

    const std::string mediaHubEp = m_server->resolveMediaHubEndpoint(sessionId, err);
    if (mediaHubEp.empty()) {
        return makeError(http::status::service_unavailable, err, req.version());
    }

    const std::string pid = m_server->nextEndpointId();
    const std::string mediaStreamId = m_server->nextSessionId("whip_");
    const std::string transportId = "tr-" + mediaStreamId;
    const std::string resourceId = "res_" + std::to_string(m_idCounter.fetch_add(1));

    auto ch = m_server->getOrCreateChannel(mediaHubEp);
    auto stub = framedag::media_hub::MediaHub::NewStub(ch);

    AnswerWaiter waiter;
    waiter.start(ch, pid);
    std::this_thread::sleep_for(25ms);

    {
        grpc::ClientContext jctx;
        framedag::media_hub::AttachEndpointRequest jreq;
        jreq.set_sessionid(sessionId);
        auto* part = jreq.mutable_endpoint();
        part->set_id(pid);
        part->set_user(user);
        part->set_role(role);
        part->set_portal("whip");
        framedag::media_hub::AttachEndpointReply jrep;
        auto st = stub->AttachEndpoint(&jctx, jreq, &jrep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    const auto offerMedia = parseOfferMedia(req.body());
    {
        grpc::ClientContext pctx;
        framedag::media_hub::MediaSessionPublish preq;
        preq.set_endpointid(pid);
        preq.set_mediastreamid(mediaStreamId);
        auto* pubInfo = preq.mutable_pubinfo();
        pubInfo->set_type("webrtc");
        pubInfo->set_transportid(transportId);
        if (offerMedia.hasAudio) {
            auto* t = pubInfo->mutable_media()->add_tracks();
            t->set_type("audio");
            t->set_mid(offerMedia.audioMid);
            t->mutable_format()->set_codec("opus_48000_2");
        }
        if (offerMedia.hasVideo) {
            auto* t = pubInfo->mutable_media()->add_tracks();
            t->set_type("video");
            t->set_mid(offerMedia.videoMid);
            t->mutable_format()->set_codec("vp8");
        }
        framedag::SimpleReply prep;
        auto st = stub->Publish(&pctx, preq, &prep);
        if (!st.ok()) {
            grpc::ClientContext lctx;
            framedag::IdRequest lreq;
            lreq.set_id(pid);
            framedag::SimpleReply lrep;
            stub->DetachEndpoint(&lctx, lreq, &lrep);
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    {
        grpc::ClientContext sctx;
        framedag::media_hub::SignalingRequest sreq;
        sreq.set_id(transportId);
        sreq.mutable_signaling()->set_type("offer");
        sreq.mutable_signaling()->set_sdp(req.body());
        framedag::SimpleReply srep;
        auto st = stub->OnSessionSignaling(&sctx, sreq, &srep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    const std::string answerSdp = waiter.wait(5000ms);
    if (answerSdp.empty()) {
        grpc::ClientContext uctx;
        framedag::media_hub::EndRequest ureq;
        ureq.set_endpointid(pid);
        ureq.set_targetid(mediaStreamId);
        framedag::SimpleReply urep;
        stub->Unpublish(&uctx, ureq, &urep);
        grpc::ClientContext lctx;
        framedag::IdRequest lreq;
        lreq.set_id(pid);
        framedag::SimpleReply lrep;
        stub->DetachEndpoint(&lctx, lreq, &lrep);
        return makeError(http::status::gateway_timeout, "Timed out waiting for SDP answer",
                         req.version());
    }

    const std::string etag = "e" + resourceId;
    {
        std::scoped_lock lock(m_mutex);
        m_resources[resourceId] = WhipWhepResource{
            resourceId, true, pid, mediaStreamId, transportId, sessionId, mediaHubEp, etag};
    }

    framedag_base::MetricsRegistry::instance().incrementCounter(
        "framedag_portal_whip_sessions_total", 1.0, "Total WHIP ingest sessions created");

    HttpResponse res{http::status::created, req.version()};
    res.set(http::field::content_type, "application/sdp");
    res.set(http::field::location, "/whip/resource/" + resourceId);
    res.set(http::field::etag, "\"" + etag + "\"");
    applyCorsHeaders(res);
    res.body() = answerSdp;
    res.prepare_payload();
    return res;
}

WhipWhepHandler::HttpResponse WhipWhepHandler::handlePostWhep(const HttpRequest& req,
                                                              const std::string& pathMediaSession,
                                                              const std::string& query)
{
    if (req.body().empty()) {
        return makeError(http::status::bad_request, "Empty SDP offer", req.version());
    }

    std::string sessionId = pathMediaSession.empty() ? getQueryParam(query, "session") : pathMediaSession;
    const std::string requestedStream = getQueryParam(query, "stream");
    std::string user = "whep-viewer";
    std::string role = "viewer";
    std::string err;

    const std::string token = extractBearerToken(req);
    if (!token.empty()) {
        if (!m_server->verifyToken(token, sessionId, user, role, err)) {
            return makeError(http::status::unauthorized, err, req.version());
        }
    }
    if (sessionId.empty()) {
        return makeError(http::status::bad_request, "sessionId or Bearer token is required", req.version());
    }

    const std::string mediaHubEp = m_server->resolveMediaHubEndpoint(sessionId, err);
    if (mediaHubEp.empty()) {
        return makeError(http::status::service_unavailable, err, req.version());
    }

    auto ch = m_server->getOrCreateChannel(mediaHubEp);
    auto stub = framedag::media_hub::MediaHub::NewStub(ch);

    std::string targetStreamId = requestedStream;
    bool targetHasAudio = true;
    bool targetHasVideo = true;
    {
        grpc::ClientContext gctx;
        framedag::media_hub::MediaStreamsReply srep;
        auto st = stub->GetMediaStreams(&gctx, framedag::Empty{}, &srep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
        bool found = false;
        for (const auto& s : srep.result()) {
            if (!targetStreamId.empty() && s.id() != targetStreamId) {
                continue;
            }
            if (targetStreamId.empty() && s.type() == "mixed" && srep.result_size() > 1) {
                // Prefer forward streams when no explicit stream query is provided.
                continue;
            }
            targetStreamId = s.id();
            targetHasAudio = false;
            targetHasVideo = false;
            for (const auto& t : s.media().tracks()) {
                if (t.type() == "audio") targetHasAudio = true;
                if (t.type() == "video") targetHasVideo = true;
            }
            found = true;
            break;
        }
        if (!found && srep.result_size() > 0 && requestedStream.empty()) {
            const auto& s = srep.result(0);
            targetStreamId = s.id();
            targetHasAudio = false;
            targetHasVideo = false;
            for (const auto& t : s.media().tracks()) {
                if (t.type() == "audio") targetHasAudio = true;
                if (t.type() == "video") targetHasVideo = true;
            }
            found = true;
        }
        if (!found) {
            return makeError(http::status::not_found, "No stream available to subscribe", req.version());
        }
    }

    const std::string pid = m_server->nextEndpointId();
    const std::string subId = m_server->nextSessionId("whep_");
    const std::string transportId = "tr-" + subId;
    const std::string resourceId = "res_" + std::to_string(m_idCounter.fetch_add(1));

    AnswerWaiter waiter;
    waiter.start(ch, pid);
    std::this_thread::sleep_for(25ms);

    {
        grpc::ClientContext jctx;
        framedag::media_hub::AttachEndpointRequest jreq;
        jreq.set_sessionid(sessionId);
        auto* part = jreq.mutable_endpoint();
        part->set_id(pid);
        part->set_user(user);
        part->set_role(role);
        part->set_portal("whep");
        framedag::media_hub::AttachEndpointReply jrep;
        auto st = stub->AttachEndpoint(&jctx, jreq, &jrep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    const auto offerMedia = parseOfferMedia(req.body());
    {
        grpc::ClientContext subCtx;
        framedag::media_hub::MediaSessionSubscribe sreq;
        sreq.set_endpointid(pid);
        sreq.set_mediasubscriptionid(subId);
        auto* info = sreq.mutable_subinfo();
        info->set_type("webrtc");
        info->set_transportid(transportId);
        if (targetHasAudio && offerMedia.hasAudio) {
            info->mutable_media()->mutable_audio()->set_from(targetStreamId);
        }
        if (targetHasVideo && offerMedia.hasVideo) {
            info->mutable_media()->mutable_video()->set_from(targetStreamId);
        }
        framedag::SimpleReply srep;
        auto st = stub->Subscribe(&subCtx, sreq, &srep);
        if (!st.ok()) {
            grpc::ClientContext lctx;
            framedag::IdRequest lreq;
            lreq.set_id(pid);
            framedag::SimpleReply lrep;
            stub->DetachEndpoint(&lctx, lreq, &lrep);
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    {
        grpc::ClientContext sctx;
        framedag::media_hub::SignalingRequest sreq;
        sreq.set_id(transportId);
        sreq.mutable_signaling()->set_type("offer");
        sreq.mutable_signaling()->set_sdp(req.body());
        framedag::SimpleReply srep;
        auto st = stub->OnSessionSignaling(&sctx, sreq, &srep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    const std::string answerSdp = waiter.wait(5000ms);
    if (answerSdp.empty()) {
        grpc::ClientContext uctx;
        framedag::media_hub::EndRequest ureq;
        ureq.set_endpointid(pid);
        ureq.set_targetid(subId);
        framedag::SimpleReply urep;
        stub->Unsubscribe(&uctx, ureq, &urep);
        grpc::ClientContext lctx;
        framedag::IdRequest lreq;
        lreq.set_id(pid);
        framedag::SimpleReply lrep;
        stub->DetachEndpoint(&lctx, lreq, &lrep);
        return makeError(http::status::gateway_timeout, "Timed out waiting for SDP answer",
                         req.version());
    }

    const std::string etag = "e" + resourceId;
    {
        std::scoped_lock lock(m_mutex);
        m_resources[resourceId] = WhipWhepResource{
            resourceId, false, pid, subId, transportId, sessionId, mediaHubEp, etag};
    }

    framedag_base::MetricsRegistry::instance().incrementCounter(
        "framedag_portal_whep_sessions_total", 1.0, "Total WHEP egress sessions created");

    HttpResponse res{http::status::created, req.version()};
    res.set(http::field::content_type, "application/sdp");
    res.set(http::field::location, "/whep/resource/" + resourceId);
    res.set(http::field::etag, "\"" + etag + "\"");
    applyCorsHeaders(res);
    res.body() = answerSdp;
    res.prepare_payload();
    return res;
}

WhipWhepHandler::HttpResponse WhipWhepHandler::handlePatchResource(const HttpRequest& req,
                                                                   bool isWhip,
                                                                   const std::string& resourceId)
{
    WhipWhepResource resource;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_resources.find(resourceId);
        if (it == m_resources.end() || it->second.isWhip != isWhip) {
            return makeError(http::status::not_found, "Resource not found", req.version());
        }
        resource = it->second;
    }

    auto stub = m_server->mediaHubStub(resource.mediaHubEndpoint);
    std::string currentMid = "0";
    int currentMlineIdx = -1;
    forEachLine(req.body(), [&](std::string_view line) {
        if (line.starts_with("m=")) {
            ++currentMlineIdx;
        } else if (line.starts_with("a=mid:")) {
            currentMid.assign(line.substr(6));
        } else if (line.starts_with("a=candidate:")) {
            grpc::ClientContext ctx;
            framedag::media_hub::SignalingRequest sreq;
            sreq.set_id(resource.transportId);
            auto* sig = sreq.mutable_signaling();
            sig->set_type("candidate");
            auto* cand = sig->mutable_candidate();
            cand->set_sdpmid(currentMid);
            cand->set_sdpmlineindex(std::to_string(std::max(0, currentMlineIdx)));
            cand->set_candidate(std::string(line.substr(2)));
            framedag::SimpleReply srep;
            stub->OnSessionSignaling(&ctx, sreq, &srep);
        } else if (line == "a=end-of-candidates") {
            grpc::ClientContext ctx;
            framedag::media_hub::SignalingRequest sreq;
            sreq.set_id(resource.transportId);
            auto* sig = sreq.mutable_signaling();
            sig->set_type("candidate");
            auto* cand = sig->mutable_candidate();
            cand->set_sdpmid(currentMid);
            cand->set_sdpmlineindex(std::to_string(std::max(0, currentMlineIdx)));
            cand->set_candidate("");
            framedag::SimpleReply srep;
            stub->OnSessionSignaling(&ctx, sreq, &srep);
        }
    });

    HttpResponse res{http::status::no_content, req.version()};
    applyCorsHeaders(res);
    res.prepare_payload();
    return res;
}

WhipWhepHandler::HttpResponse WhipWhepHandler::handleDeleteResource(const HttpRequest& req,
                                                                    bool isWhip,
                                                                    const std::string& resourceId)
{
    WhipWhepResource resource;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_resources.find(resourceId);
        if (it == m_resources.end() || it->second.isWhip != isWhip) {
            return makeError(http::status::not_found, "Resource not found", req.version());
        }
        resource = it->second;
        m_resources.erase(it);
    }

    auto stub = m_server->mediaHubStub(resource.mediaHubEndpoint);
    {
        grpc::ClientContext ctx;
        framedag::media_hub::EndRequest ereq;
        ereq.set_endpointid(resource.endpointId);
        ereq.set_targetid(resource.mediaTargetId);
        framedag::SimpleReply erep;
        if (isWhip) {
            stub->Unpublish(&ctx, ereq, &erep);
        } else {
            stub->Unsubscribe(&ctx, ereq, &erep);
        }
    }
    {
        grpc::ClientContext lctx;
        framedag::IdRequest lreq;
        lreq.set_id(resource.endpointId);
        framedag::SimpleReply lrep;
        stub->DetachEndpoint(&lctx, lreq, &lrep);
    }

    HttpResponse res{http::status::ok, req.version()};
    applyCorsHeaders(res);
    res.body() = "ok";
    res.prepare_payload();
    return res;
}

} // namespace framedag_portal

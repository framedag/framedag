// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "WhipWhepHandler.h"

#include <chrono>
#include <condition_variable>
#include <sstream>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <nlohmann/json.hpp>

#include <Metrics.h>

#include "PortalServer.h"

namespace owt_portal {

namespace http = boost::beast::http;
using json = nlohmann::json;

namespace {

std::string stripQuery(const std::string& target, std::string& queryOut)
{
    const size_t q = target.find('?');
    if (q == std::string::npos) {
        queryOut.clear();
        return target;
    }
    queryOut = target.substr(q + 1);
    return target.substr(0, q);
}

std::string getQueryParam(const std::string& query, const std::string& key)
{
    size_t pos = 0;
    while (pos < query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string pair =
            query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        const size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) {
            return pair.substr(eq + 1);
        }
        if (amp == std::string::npos) break;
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

ParsedOfferMedia parseOfferMedia(const std::string& sdp)
{
    ParsedOfferMedia out;
    std::istringstream iss(sdp);
    std::string line;
    std::string curKind;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("m=audio", 0) == 0) {
            out.hasAudio = true;
            curKind = "audio";
        } else if (line.rfind("m=video", 0) == 0) {
            out.hasVideo = true;
            curKind = "video";
        } else if (line.rfind("a=mid:", 0) == 0) {
            const std::string mid = line.substr(6);
            if (curKind == "audio") out.audioMid = mid;
            else if (curKind == "video") out.videoMid = mid;
        }
    }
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
    std::string val(it->value());
    if (val.size() > 7 &&
        (val.rfind("Bearer ", 0) == 0 || val.rfind("bearer ", 0) == 0)) {
        return val.substr(7);
    }
    return {};
}

struct AnswerWaiter {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    std::string sdp;
    grpc::ClientContext ctx;
    std::thread thread;

    void start(std::shared_ptr<grpc::Channel> ch, const std::string& participantId)
    {
        thread = std::thread([this, ch = std::move(ch), participantId] {
            auto stub = owt::conference_agent::ConferenceAgent::NewStub(ch);
            owt::IdRequest req;
            req.set_id(participantId);
            auto reader = stub->ListenToNotifications(&ctx, req);
            owt::conference_agent::SignalingNotification notif;
            while (reader->Read(&notif)) {
                if (notif.name() == "soac") {
                    auto j = json::parse(notif.data(), nullptr, false);
                    if (!j.is_discarded() && j.contains("signaling") && j["signaling"].is_object()) {
                        const auto& sig = j["signaling"];
                        if (sig.value("type", "") == "answer" && sig.contains("sdp") &&
                            sig["sdp"].is_string()) {
                            std::lock_guard<std::mutex> lock(mutex);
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

    std::string wait(int timeoutMs)
    {
        std::string result;
        {
            std::unique_lock<std::mutex> lock(mutex);
            cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return done; });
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
    return target == "/whip" || target.rfind("/whip/", 0) == 0 ||
           target.rfind("/whip?", 0) == 0 ||
           target == "/whep" || target.rfind("/whep/", 0) == 0 ||
           target.rfind("/whep?", 0) == 0;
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

WhipWhepHandler::HttpResponse WhipWhepHandler::makeError(http::status status,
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
        if (path.rfind("/whip/", 0) == 0 && path.rfind("/whip/resource/", 0) != 0) {
            return handlePostWhip(req, path.substr(6), query);
        }
        if (path == "/whep") {
            return handlePostWhep(req, "", query);
        }
        if (path.rfind("/whep/", 0) == 0 && path.rfind("/whep/resource/", 0) != 0) {
            return handlePostWhep(req, path.substr(6), query);
        }
    } else if (req.method() == http::verb::patch) {
        if (path.rfind("/whip/resource/", 0) == 0) {
            return handlePatchResource(req, true, path.substr(15));
        }
        if (path.rfind("/whep/resource/", 0) == 0) {
            return handlePatchResource(req, false, path.substr(15));
        }
    } else if (req.method() == http::verb::delete_) {
        if (path.rfind("/whip/resource/", 0) == 0) {
            return handleDeleteResource(req, true, path.substr(15));
        }
        if (path.rfind("/whep/resource/", 0) == 0) {
            return handleDeleteResource(req, false, path.substr(15));
        }
    }

    return makeError(http::status::not_found, "WHIP/WHEP endpoint not found", req.version());
}

WhipWhepHandler::HttpResponse WhipWhepHandler::handlePostWhip(const HttpRequest& req,
                                                              const std::string& pathRoom,
                                                              const std::string& query)
{
    if (req.body().empty()) {
        return makeError(http::status::bad_request, "Empty SDP offer", req.version());
    }

    std::string roomId = pathRoom.empty() ? getQueryParam(query, "room") : pathRoom;
    std::string user = "whip-publisher";
    std::string role = "presenter";
    std::string err;

    const std::string token = extractBearerToken(req);
    if (!token.empty()) {
        if (!m_server->verifyToken(token, roomId, user, role, err)) {
            return makeError(http::status::unauthorized, err, req.version());
        }
    }
    if (roomId.empty()) {
        return makeError(http::status::bad_request, "roomId or Bearer token is required", req.version());
    }

    const std::string confEp = m_server->resolveConferenceEndpoint(roomId, err);
    if (confEp.empty()) {
        return makeError(http::status::service_unavailable, err, req.version());
    }

    const std::string pid = m_server->nextParticipantId();
    const std::string streamId = m_server->nextSessionId("whip_");
    const std::string transportId = "tr-" + streamId;
    const std::string resourceId = "res_" + std::to_string(m_idCounter.fetch_add(1));

    auto ch = m_server->getOrCreateChannel(confEp);
    auto stub = owt::conference_agent::ConferenceAgent::NewStub(ch);

    AnswerWaiter waiter;
    waiter.start(ch, pid);
    std::this_thread::sleep_for(std::chrono::milliseconds(25));

    {
        grpc::ClientContext jctx;
        owt::conference_agent::JoinRequest jreq;
        jreq.set_roomid(roomId);
        auto* part = jreq.mutable_participant();
        part->set_id(pid);
        part->set_user(user);
        part->set_role(role);
        part->set_portal("whip");
        owt::conference_agent::JoinReply jrep;
        auto st = stub->Join(&jctx, jreq, &jrep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    const auto offerMedia = parseOfferMedia(req.body());
    {
        grpc::ClientContext pctx;
        owt::conference_agent::RoomPublish preq;
        preq.set_participantid(pid);
        preq.set_streamid(streamId);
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
        owt::SimpleReply prep;
        auto st = stub->Publish(&pctx, preq, &prep);
        if (!st.ok()) {
            grpc::ClientContext lctx;
            owt::IdRequest lreq;
            lreq.set_id(pid);
            owt::SimpleReply lrep;
            stub->Leave(&lctx, lreq, &lrep);
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    {
        grpc::ClientContext sctx;
        owt::conference_agent::SignalingRequest sreq;
        sreq.set_id(transportId);
        sreq.mutable_signaling()->set_type("offer");
        sreq.mutable_signaling()->set_sdp(req.body());
        owt::SimpleReply srep;
        auto st = stub->OnSessionSignaling(&sctx, sreq, &srep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    const std::string answerSdp = waiter.wait(5000);
    if (answerSdp.empty()) {
        grpc::ClientContext uctx;
        owt::conference_agent::EndRequest ureq;
        ureq.set_participantid(pid);
        ureq.set_sessionid(streamId);
        owt::SimpleReply urep;
        stub->Unpublish(&uctx, ureq, &urep);
        grpc::ClientContext lctx;
        owt::IdRequest lreq;
        lreq.set_id(pid);
        owt::SimpleReply lrep;
        stub->Leave(&lctx, lreq, &lrep);
        return makeError(http::status::gateway_timeout, "Timed out waiting for SDP answer",
                         req.version());
    }

    const std::string etag = "e" + resourceId;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_resources[resourceId] = WhipWhepResource{
            resourceId, true, pid, streamId, transportId, roomId, confEp, etag};
    }

    owt_base::MetricsRegistry::instance().incrementCounter(
        "owt_portal_whip_sessions_total", 1.0, "Total WHIP ingest sessions created");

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
                                                              const std::string& pathRoom,
                                                              const std::string& query)
{
    if (req.body().empty()) {
        return makeError(http::status::bad_request, "Empty SDP offer", req.version());
    }

    std::string roomId = pathRoom.empty() ? getQueryParam(query, "room") : pathRoom;
    const std::string requestedStream = getQueryParam(query, "stream");
    std::string user = "whep-viewer";
    std::string role = "viewer";
    std::string err;

    const std::string token = extractBearerToken(req);
    if (!token.empty()) {
        if (!m_server->verifyToken(token, roomId, user, role, err)) {
            return makeError(http::status::unauthorized, err, req.version());
        }
    }
    if (roomId.empty()) {
        return makeError(http::status::bad_request, "roomId or Bearer token is required", req.version());
    }

    const std::string confEp = m_server->resolveConferenceEndpoint(roomId, err);
    if (confEp.empty()) {
        return makeError(http::status::service_unavailable, err, req.version());
    }

    auto ch = m_server->getOrCreateChannel(confEp);
    auto stub = owt::conference_agent::ConferenceAgent::NewStub(ch);

    std::string targetStreamId = requestedStream;
    bool targetHasAudio = true;
    bool targetHasVideo = true;
    {
        grpc::ClientContext gctx;
        owt::conference_agent::StreamsReply srep;
        auto st = stub->GetStreams(&gctx, owt::Empty{}, &srep);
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

    const std::string pid = m_server->nextParticipantId();
    const std::string subId = m_server->nextSessionId("whep_");
    const std::string transportId = "tr-" + subId;
    const std::string resourceId = "res_" + std::to_string(m_idCounter.fetch_add(1));

    AnswerWaiter waiter;
    waiter.start(ch, pid);
    std::this_thread::sleep_for(std::chrono::milliseconds(25));

    {
        grpc::ClientContext jctx;
        owt::conference_agent::JoinRequest jreq;
        jreq.set_roomid(roomId);
        auto* part = jreq.mutable_participant();
        part->set_id(pid);
        part->set_user(user);
        part->set_role(role);
        part->set_portal("whep");
        owt::conference_agent::JoinReply jrep;
        auto st = stub->Join(&jctx, jreq, &jrep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    const auto offerMedia = parseOfferMedia(req.body());
    {
        grpc::ClientContext subCtx;
        owt::conference_agent::RoomSubscribe sreq;
        sreq.set_participantid(pid);
        sreq.set_subscriptionid(subId);
        auto* info = sreq.mutable_subinfo();
        info->set_type("webrtc");
        info->set_transportid(transportId);
        if (targetHasAudio && offerMedia.hasAudio) {
            info->mutable_media()->mutable_audio()->set_from(targetStreamId);
        }
        if (targetHasVideo && offerMedia.hasVideo) {
            info->mutable_media()->mutable_video()->set_from(targetStreamId);
        }
        owt::SimpleReply srep;
        auto st = stub->Subscribe(&subCtx, sreq, &srep);
        if (!st.ok()) {
            grpc::ClientContext lctx;
            owt::IdRequest lreq;
            lreq.set_id(pid);
            owt::SimpleReply lrep;
            stub->Leave(&lctx, lreq, &lrep);
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    {
        grpc::ClientContext sctx;
        owt::conference_agent::SignalingRequest sreq;
        sreq.set_id(transportId);
        sreq.mutable_signaling()->set_type("offer");
        sreq.mutable_signaling()->set_sdp(req.body());
        owt::SimpleReply srep;
        auto st = stub->OnSessionSignaling(&sctx, sreq, &srep);
        if (!st.ok()) {
            return makeError(http::status::internal_server_error, st.error_message(), req.version());
        }
    }

    const std::string answerSdp = waiter.wait(5000);
    if (answerSdp.empty()) {
        grpc::ClientContext uctx;
        owt::conference_agent::EndRequest ureq;
        ureq.set_participantid(pid);
        ureq.set_sessionid(subId);
        owt::SimpleReply urep;
        stub->Unsubscribe(&uctx, ureq, &urep);
        grpc::ClientContext lctx;
        owt::IdRequest lreq;
        lreq.set_id(pid);
        owt::SimpleReply lrep;
        stub->Leave(&lctx, lreq, &lrep);
        return makeError(http::status::gateway_timeout, "Timed out waiting for SDP answer",
                         req.version());
    }

    const std::string etag = "e" + resourceId;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_resources[resourceId] = WhipWhepResource{
            resourceId, false, pid, subId, transportId, roomId, confEp, etag};
    }

    owt_base::MetricsRegistry::instance().incrementCounter(
        "owt_portal_whep_sessions_total", 1.0, "Total WHEP egress sessions created");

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
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_resources.find(resourceId);
        if (it == m_resources.end() || it->second.isWhip != isWhip) {
            return makeError(http::status::not_found, "Resource not found", req.version());
        }
        resource = it->second;
    }

    auto stub = m_server->conferenceStub(resource.confEndpoint);
    std::istringstream iss(req.body());
    std::string line;
    std::string currentMid = "0";
    int currentMlineIdx = -1;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("m=", 0) == 0) {
            ++currentMlineIdx;
        } else if (line.rfind("a=mid:", 0) == 0) {
            currentMid = line.substr(6);
        } else if (line.rfind("a=candidate:", 0) == 0) {
            grpc::ClientContext ctx;
            owt::conference_agent::SignalingRequest sreq;
            sreq.set_id(resource.transportId);
            auto* sig = sreq.mutable_signaling();
            sig->set_type("candidate");
            auto* cand = sig->mutable_candidate();
            cand->set_sdpmid(currentMid);
            cand->set_sdpmlineindex(std::to_string(std::max(0, currentMlineIdx)));
            cand->set_candidate(line.substr(2));
            owt::SimpleReply srep;
            stub->OnSessionSignaling(&ctx, sreq, &srep);
        } else if (line == "a=end-of-candidates") {
            grpc::ClientContext ctx;
            owt::conference_agent::SignalingRequest sreq;
            sreq.set_id(resource.transportId);
            auto* sig = sreq.mutable_signaling();
            sig->set_type("candidate");
            auto* cand = sig->mutable_candidate();
            cand->set_sdpmid(currentMid);
            cand->set_sdpmlineindex(std::to_string(std::max(0, currentMlineIdx)));
            cand->set_candidate("");
            owt::SimpleReply srep;
            stub->OnSessionSignaling(&ctx, sreq, &srep);
        }
    }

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
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_resources.find(resourceId);
        if (it == m_resources.end() || it->second.isWhip != isWhip) {
            return makeError(http::status::not_found, "Resource not found", req.version());
        }
        resource = it->second;
        m_resources.erase(it);
    }

    auto stub = m_server->conferenceStub(resource.confEndpoint);
    {
        grpc::ClientContext ctx;
        owt::conference_agent::EndRequest ereq;
        ereq.set_participantid(resource.participantId);
        ereq.set_sessionid(resource.sessionId);
        owt::SimpleReply erep;
        if (isWhip) {
            stub->Unpublish(&ctx, ereq, &erep);
        } else {
            stub->Unsubscribe(&ctx, ereq, &erep);
        }
    }
    {
        grpc::ClientContext lctx;
        owt::IdRequest lreq;
        lreq.set_id(resource.participantId);
        owt::SimpleReply lrep;
        stub->Leave(&lctx, lreq, &lrep);
    }

    HttpResponse res{http::status::ok, req.version()};
    applyCorsHeaders(res);
    res.body() = "ok";
    res.prepare_payload();
    return res;
}

} // namespace owt_portal

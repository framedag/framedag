// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "PortalServer.h"
#include "WhipWhepHandler.h"

#include <charconv>
#include <chrono>
#include <optional>
#include <string_view>

#include <asio/ssl/context.hpp>
#include <crow.h>
#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXSocketTLSOptions.h>
#include <nlohmann/json.hpp>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <Crypto.h>
#include <Jwt.h>
#include <Metrics.h>
#include "CrowBridge.h"
#include "NetHttp.h"

namespace framedag_portal {

DEFINE_LOGGER(PortalServer, "framedag.PortalServer");

using namespace std::chrono_literals;

namespace {

namespace http = framedag_net::http;
using json = nlohmann::json;

bool splitHostPort(std::string_view addr, std::string& hostOut, uint16_t& portOut)
{
    const size_t colon = addr.rfind(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= addr.size()) {
        return false;
    }
    const std::string_view portPart = addr.substr(colon + 1);
    int p = 0;
    const auto [ptr, ec] = std::from_chars(portPart.data(), portPart.data() + portPart.size(), p);
    if (ec != std::errc{} || ptr != portPart.data() + portPart.size() || p <= 0 || p > 65535) {
        return false;
    }
    hostOut = std::string(addr.substr(0, colon));
    portOut = static_cast<uint16_t>(p);
    return true;
}

json permissionToJson(const framedag::media_hub::Permission& p)
{
    return {
        {"publish", {{"audio", p.publish().audio()}, {"video", p.publish().video()}}},
        {"subscribe", {{"audio", p.subscribe().audio()}, {"video", p.subscribe().video()}}},
    };
}

json endpointToJson(const framedag::media_hub::Endpoint& p)
{
    json j = {{"id", p.id()}, {"user", p.user()}, {"role", p.role()}};
    if (p.has_permission()) {
        j["permission"] = permissionToJson(p.permission());
    }
    return j;
}

json mediaStreamToJson(const framedag::media_hub::MediaStream& s)
{
    json tracks = json::array();
    for (const auto& t : s.media().tracks()) {
        json tj = {{"id", t.id()}, {"type", t.type()}, {"status", t.status()}, {"mid", t.mid()}};
        if (t.has_format()) {
            tj["format"] = {{"codec", t.format().codec()}};
        }
        tracks.push_back(std::move(tj));
    }
    json inViews = json::array();
    for (const auto& v : s.info().inviews()) {
        inViews.push_back(v);
    }
    return {
        {"id", s.id()},
        {"type", s.type()},
        {"media", {{"tracks", tracks}}},
        {"info", {{"owner", s.info().owner()},
                  {"type", s.info().type()},
                  {"inViews", inViews},
                  {"label", s.info().label()}}},
    };
}

json attachReplyToJson(const framedag::media_hub::AttachEndpointReply& rep)
{
    json endpoints = json::array();
    for (const auto& p : rep.session().endpoints()) {
        endpoints.push_back(endpointToJson(p));
    }
    json mediaStreams = json::array();
    for (const auto& s : rep.session().mediastreams()) {
        mediaStreams.push_back(mediaStreamToJson(s));
    }
    json views = json::array();
    for (const auto& v : rep.session().views()) {
        views.push_back(v);
    }
    return {
        {"permission", permissionToJson(rep.permission())},
        {"session", {
            {"id", rep.session().id()},
            {"views", views},
            {"endpoints", endpoints},
            {"mediaStreams", mediaStreams},
        }},
    };
}

} // namespace

// ---------- WsSession ----------

class PortalServer::WsSession : public std::enable_shared_from_this<PortalServer::WsSession> {
public:
    explicit WsSession(PortalServer* owner)
        : m_owner(owner)
    {
        framedag_base::MetricsRegistry::instance().incrementCounter(
            "framedag_portal_ws_connections_total", 1.0, "Total WebSocket connections accepted");
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_portal_ws_connections_active", 1.0, "Currently active WebSocket connections");
    }

    ~WsSession()
    {
        decrementActiveGaugeOnce();
        stopNotificationThread();
    }

    void attachConnection(crow::websocket::connection* conn)
    {
        std::scoped_lock lock(m_connMutex);
        m_conn = conn;
    }

    void onMessage(const std::string& raw, bool isBinary)
    {
        if (isBinary) {
            return;
        }
        handleMessage(raw);
    }

    void onClosed()
    {
        m_closed.store(true, std::memory_order_release);
        {
            std::scoped_lock lock(m_connMutex);
            m_conn = nullptr;
        }
        decrementActiveGaugeOnce();
        stopNotificationThread();
        leaveIfJoined();
    }

    void sendText(std::string payload)
    {
        if (m_closed.load(std::memory_order_acquire)) {
            return;
        }
        std::scoped_lock lock(m_connMutex);
        if (!m_conn || m_closed.load(std::memory_order_acquire)) {
            return;
        }
        m_conn->send_text(std::move(payload));
    }

    void closeFromServer()
    {
        if (m_closed.exchange(true, std::memory_order_acq_rel)) {
            stopNotificationThread();
            return;
        }
        stopNotificationThread();
        leaveIfJoined();
        std::scoped_lock lock(m_connMutex);
        if (m_conn) {
            m_conn->close("Server shutting down");
            m_conn = nullptr;
        }
    }

private:
    void sendReply(const json& reqId, const json& data)
    {
        json reply = {{"status", "ok"}, {"data", data}};
        if (!reqId.is_null()) {
            reply["id"] = reqId;
        }
        sendText(reply.dump());
    }

    void sendError(const json& reqId, const std::string& error)
    {
        json reply = {{"status", "error"}, {"error", error}};
        if (!reqId.is_null()) {
            reply["id"] = reqId;
        }
        sendText(reply.dump());
    }

    void startNotificationThread(const std::string& mediaHubEndpoint, const std::string& endpointId)
    {
        stopNotificationThread();
        auto ctx = std::make_unique<grpc::ClientContext>();
        grpc::ClientContext* rawCtx = ctx.get();
        auto ch = m_owner->getOrCreateChannel(mediaHubEndpoint);
        std::weak_ptr<WsSession> weakSelf = shared_from_this();

        std::jthread t([weakSelf, ch, endpointId, rawCtx] {
            auto stub = framedag::media_hub::MediaHub::NewStub(ch);
            framedag::IdRequest req;
            req.set_id(endpointId);
            auto reader = stub->ListenToNotifications(rawCtx, req);
            framedag::media_hub::SignalingNotification notif;
            while (reader->Read(&notif)) {
                auto self = weakSelf.lock();
                if (!self) {
                    break;
                }
                json payload = json::parse(notif.data(), nullptr, false);
                json push = {
                    {"event", notif.name()},
                    {"data", payload.is_discarded() ? json(notif.data()) : payload},
                };
                if (notif.has_from()) {
                    push["from"] = notif.from();
                }
                self->sendText(push.dump());
            }
            (void)reader->Finish();
        });

        std::scoped_lock lock(m_stateMutex);
        m_notifyCtx = std::move(ctx);
        m_notifyThread = std::move(t);
    }

    void cancelNotificationContext()
    {
        std::scoped_lock lock(m_stateMutex);
        if (m_notifyCtx) {
            m_notifyCtx->TryCancel();
        }
    }

    void stopNotificationThread()
    {
        std::jthread toJoin;
        {
            std::scoped_lock lock(m_stateMutex);
            if (m_notifyCtx) {
                m_notifyCtx->TryCancel();
            }
            if (m_notifyThread.joinable()) {
                toJoin = std::move(m_notifyThread);
            }
        }
        if (toJoin.joinable() && toJoin.get_id() != std::this_thread::get_id()) {
            toJoin.join();
        }
        std::scoped_lock lock(m_stateMutex);
        m_notifyCtx.reset();
    }

    void decrementActiveGaugeOnce()
    {
        if (!m_activeGaugeDecremented.exchange(true, std::memory_order_acq_rel)) {
            framedag_base::MetricsRegistry::instance().addGauge(
                "framedag_portal_ws_connections_active", -1.0, "Currently active WebSocket connections");
        }
    }

    void leaveIfJoined()
    {
        std::string mediaHubEp;
        std::string pid;
        {
            std::scoped_lock lock(m_stateMutex);
            if (!m_loggedIn) {
                return;
            }
            m_loggedIn = false;
            mediaHubEp = std::move(m_mediaHubEndpoint);
            pid = std::move(m_endpointId);
        }
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_portal_logged_in_endpoints", -1.0, "Currently logged in endpoints");
        if (!mediaHubEp.empty() && !pid.empty()) {
            auto stub = m_owner->mediaHubStub(mediaHubEp);
            grpc::ClientContext ctx;
            framedag::IdRequest req;
            req.set_id(pid);
            framedag::SimpleReply rep;
            stub->DetachEndpoint(&ctx, req, &rep);
        }
    }

    void handleMessage(const std::string& raw)
    {
        framedag_base::MetricsRegistry::instance().incrementCounter(
            "framedag_portal_ws_messages_total", 1.0, "Total WebSocket JSON messages received");
        auto msg = json::parse(raw, nullptr, false);
        if (msg.is_discarded() || !msg.is_object()) {
            sendError(nullptr, "invalid JSON message");
            return;
        }
        const json reqId = msg.contains("id") ? msg["id"] : json(nullptr);
        const std::string event = msg.value("event", "");
        const json data = msg.contains("data") ? msg["data"] : json::object();

        if (event == "login") {
            handleLogin(reqId, data);
        } else if (event == "relogin") {
            handleRelogin(reqId, data);
        } else if (event == "logout") {
            stopNotificationThread();
            leaveIfJoined();
            sendReply(reqId, json::object());
        } else if (event == "refreshReconnectionTicket") {
            std::string pid, sessionId, user, role, mediaHubEp;
            {
                std::scoped_lock lock(m_stateMutex);
                if (!m_loggedIn) {
                    sendError(reqId, "not logged in");
                    return;
                }
                pid = m_endpointId;
                sessionId = m_sessionId;
                user = m_user;
                role = m_role;
                mediaHubEp = m_mediaHubEndpoint;
            }
            m_owner->saveTicketSession(pid, sessionId, user, role, mediaHubEp);
            sendReply(reqId, m_owner->makeReconnectionTicket(pid));
        } else if (event == "text") {
            handleText(reqId, data);
        } else if (event == "publish") {
            handlePublish(reqId, data);
        } else if (event == "unpublish") {
            handleUnpublish(reqId, data);
        } else if (event == "subscribe") {
            handleSubscribe(reqId, data);
        } else if (event == "unsubscribe") {
            handleUnsubscribe(reqId, data);
        } else if (event == "soac") {
            handleSoac(reqId, data);
        } else if (event == "media-stream-control") {
            handleMediaStreamControl(reqId, data);
        } else if (event == "media-subscription-control") {
            handleMediaSubscriptionControl(reqId, data);
        } else {
            sendError(reqId, "unknown event: " + event);
        }
    }

    void handleLogin(const json& reqId, const json& data)
    {
        {
            std::scoped_lock lock(m_stateMutex);
            if (m_loggedIn) {
                sendError(reqId, "already logged in");
                return;
            }
        }
        if (!data.contains("token") || !data["token"].is_string()) {
            sendError(reqId, "missing token");
            return;
        }
        std::string sessionId, user, role, err;
        if (!m_owner->verifyToken(data["token"].get<std::string>(), sessionId, user, role, err)) {
            sendError(reqId, err);
            return;
        }
        const std::string mediaHubEp = m_owner->resolveMediaHubEndpoint(sessionId, err);
        if (mediaHubEp.empty()) {
            sendError(reqId, err);
            return;
        }

        const std::string pid = m_owner->nextEndpointId();
        startNotificationThread(mediaHubEp, pid);
        std::this_thread::sleep_for(20ms);

        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::media_hub::AttachEndpointRequest jreq;
        jreq.set_sessionid(sessionId);
        auto* part = jreq.mutable_endpoint();
        part->set_id(pid);
        part->set_user(user);
        part->set_role(role);
        part->set_portal(m_owner->m_config.workerId);
        framedag::media_hub::AttachEndpointReply jrep;
        auto st = stub->AttachEndpoint(&ctx, jreq, &jrep);
        if (!st.ok()) {
            stopNotificationThread();
            sendError(reqId, st.error_message());
            return;
        }

        {
            std::scoped_lock lock(m_stateMutex);
            m_loggedIn = true;
            m_endpointId = pid;
            m_sessionId = sessionId;
            m_user = user;
            m_role = role;
            m_mediaHubEndpoint = mediaHubEp;
        }
        m_owner->saveTicketSession(pid, sessionId, user, role, mediaHubEp);
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_portal_logged_in_endpoints", 1.0, "Currently logged in endpoints");

        json out = attachReplyToJson(jrep);
        out["id"] = pid;
        out["user"] = user;
        out["role"] = role;
        out["reconnectionTicket"] = m_owner->makeReconnectionTicket(pid);
        sendReply(reqId, out);
    }

    void handleRelogin(const json& reqId, const json& data)
    {
        {
            std::scoped_lock lock(m_stateMutex);
            if (m_loggedIn) {
                sendError(reqId, "already logged in");
                return;
            }
        }
        std::string ticket;
        if (data.is_string()) {
            ticket = data.get<std::string>();
        } else if (data.is_object() && data.contains("ticket") && data["ticket"].is_string()) {
            ticket = data["ticket"].get<std::string>();
        }
        if (ticket.empty()) {
            sendError(reqId, "missing reconnection ticket");
            return;
        }
        std::string pid, err;
        if (!m_owner->verifyReconnectionTicket(ticket, pid, err)) {
            sendError(reqId, err);
            return;
        }
        auto rec = m_owner->lookupTicketSession(pid);
        if (!rec) {
            sendError(reqId, "reconnection session expired or not found");
            return;
        }

        startNotificationThread(rec->mediaHubEndpoint, pid);
        std::this_thread::sleep_for(20ms);

        auto stub = m_owner->mediaHubStub(rec->mediaHubEndpoint);
        grpc::ClientContext ctx;
        framedag::media_hub::AttachEndpointRequest jreq;
        jreq.set_sessionid(rec->sessionId);
        auto* part = jreq.mutable_endpoint();
        part->set_id(pid);
        part->set_user(rec->user);
        part->set_role(rec->role);
        part->set_portal(m_owner->m_config.workerId);
        framedag::media_hub::AttachEndpointReply jrep;
        auto st = stub->AttachEndpoint(&ctx, jreq, &jrep);
        if (!st.ok()) {
            stopNotificationThread();
            sendError(reqId, st.error_message());
            return;
        }

        {
            std::scoped_lock lock(m_stateMutex);
            m_loggedIn = true;
            m_endpointId = pid;
            m_sessionId = rec->sessionId;
            m_user = rec->user;
            m_role = rec->role;
            m_mediaHubEndpoint = rec->mediaHubEndpoint;
        }
        m_owner->saveTicketSession(pid, rec->sessionId, rec->user, rec->role, rec->mediaHubEndpoint);
        framedag_base::MetricsRegistry::instance().incrementCounter(
            "framedag_portal_relogins_total", 1.0, "Total successful WebSocket session relogins");
        framedag_base::MetricsRegistry::instance().addGauge(
            "framedag_portal_logged_in_endpoints", 1.0, "Currently logged in endpoints");

        json out = attachReplyToJson(jrep);
        out["id"] = pid;
        out["user"] = rec->user;
        out["role"] = rec->role;
        out["reconnectionTicket"] = m_owner->makeReconnectionTicket(pid);
        sendReply(reqId, out);
    }

    bool getSessionInfo(std::string& pidOut, std::string& mediaHubEpOut)
    {
        std::scoped_lock lock(m_stateMutex);
        if (!m_loggedIn) {
            return false;
        }
        pidOut = m_endpointId;
        mediaHubEpOut = m_mediaHubEndpoint;
        return true;
    }

    void handleText(const json& reqId, const json& data)
    {
        std::string pid, mediaHubEp;
        if (!getSessionInfo(pid, mediaHubEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::media_hub::TextRequest req;
        req.set_from(pid);
        req.set_to(data.value("to", "all"));
        req.set_message(data.value("message", ""));
        framedag::SimpleReply rep;
        auto st = stub->Text(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handlePublish(const json& reqId, const json& data)
    {
        std::string pid, mediaHubEp;
        if (!getSessionInfo(pid, mediaHubEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        const std::string mediaStreamId =
            data.contains("id") && data["id"].is_string() && !data["id"].get<std::string>().empty()
                ? data["id"].get<std::string>()
                : m_owner->nextSessionId("pub_");
        std::string transportId = "tr-" + mediaStreamId;
        if (data.contains("transport") && data["transport"].is_object() &&
            data["transport"].contains("id") && data["transport"]["id"].is_string()) {
            transportId = data["transport"]["id"].get<std::string>();
        }

        framedag::media_hub::MediaSessionPublish req;
        req.set_endpointid(pid);
        req.set_mediastreamid(mediaStreamId);
        auto* pubInfo = req.mutable_pubinfo();
        pubInfo->set_type(data.value("type", "webrtc"));
        pubInfo->set_transportid(transportId);
        if (data.contains("media") && data["media"].is_object()) {
            const auto& m = data["media"];
            if (m.contains("tracks") && m["tracks"].is_array()) {
                for (const auto& t : m["tracks"]) {
                    auto* pt = pubInfo->mutable_media()->add_tracks();
                    pt->set_type(t.value("type", "video"));
                    if (t.contains("mid") && t["mid"].is_string()) {
                        pt->set_mid(t["mid"].get<std::string>());
                    }
                    if (t.contains("format") && t["format"].is_object()) {
                        pt->mutable_format()->set_codec(t["format"].value("codec", ""));
                    }
                }
            }
            if (m.contains("audio") && m["audio"].is_object()) {
                pubInfo->mutable_media()->mutable_audio()->set_codec(
                    m["audio"].value("codec", "opus_48000_2"));
            }
            if (m.contains("video") && m["video"].is_object()) {
                pubInfo->mutable_media()->mutable_video()->set_codec(
                    m["video"].value("codec", "vp8"));
            }
        }

        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::SimpleReply rep;
        auto st = stub->Publish(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json{{"id", mediaStreamId}, {"transportId", transportId}});
    }

    void handleUnpublish(const json& reqId, const json& data)
    {
        std::string pid, mediaHubEp;
        if (!getSessionInfo(pid, mediaHubEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::media_hub::EndRequest req;
        req.set_endpointid(pid);
        req.set_targetid(data.value("id", ""));
        framedag::SimpleReply rep;
        auto st = stub->Unpublish(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handleSubscribe(const json& reqId, const json& data)
    {
        std::string pid, mediaHubEp;
        if (!getSessionInfo(pid, mediaHubEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        const std::string subId =
            data.contains("id") && data["id"].is_string() && !data["id"].get<std::string>().empty()
                ? data["id"].get<std::string>()
                : m_owner->nextSessionId("sub_");
        std::string transportId = "tr-" + subId;
        if (data.contains("transport") && data["transport"].is_object() &&
            data["transport"].contains("id") && data["transport"]["id"].is_string()) {
            transportId = data["transport"]["id"].get<std::string>();
        }

        framedag::media_hub::MediaSessionSubscribe req;
        req.set_endpointid(pid);
        req.set_mediasubscriptionid(subId);
        auto* subInfo = req.mutable_subinfo();
        subInfo->set_type(data.value("type", "webrtc"));
        subInfo->set_transportid(transportId);
        if (data.contains("media") && data["media"].is_object()) {
            const auto& m = data["media"];
            if (m.contains("audio") && m["audio"].is_object()) {
                subInfo->mutable_media()->mutable_audio()->set_from(
                    m["audio"].value("from", ""));
            }
            if (m.contains("video") && m["video"].is_object()) {
                subInfo->mutable_media()->mutable_video()->set_from(
                    m["video"].value("from", ""));
            }
            if (m.contains("tracks") && m["tracks"].is_array()) {
                for (const auto& t : m["tracks"]) {
                    auto* pt = subInfo->mutable_media()->add_tracks();
                    pt->set_type(t.value("type", "video"));
                    if (t.contains("from") && t["from"].is_string()) {
                        pt->set_from(t["from"].get<std::string>());
                    }
                }
            }
        }

        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::SimpleReply rep;
        auto st = stub->Subscribe(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json{{"id", subId}, {"transportId", transportId}});
    }

    void handleUnsubscribe(const json& reqId, const json& data)
    {
        std::string pid, mediaHubEp;
        if (!getSessionInfo(pid, mediaHubEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::media_hub::EndRequest req;
        req.set_endpointid(pid);
        req.set_targetid(data.value("id", ""));
        framedag::SimpleReply rep;
        auto st = stub->Unsubscribe(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handleSoac(const json& reqId, const json& data)
    {
        std::string pid, mediaHubEp;
        if (!getSessionInfo(pid, mediaHubEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        framedag::media_hub::SignalingRequest req;
        req.set_id(data.value("id", ""));
        if (data.contains("signaling") && data["signaling"].is_object()) {
            const auto& sig = data["signaling"];
            auto* out = req.mutable_signaling();
            out->set_type(sig.value("type", ""));
            if (sig.contains("sdp") && sig["sdp"].is_string()) {
                out->set_sdp(sig["sdp"].get<std::string>());
            }
            if (sig.contains("candidate") && sig["candidate"].is_object()) {
                const auto& c = sig["candidate"];
                auto* pc = out->mutable_candidate();
                pc->set_sdpmid(c.value("sdpMid", "0"));
                if (c.contains("sdpMLineIndex")) {
                    if (c["sdpMLineIndex"].is_string()) {
                        pc->set_sdpmlineindex(c["sdpMLineIndex"].get<std::string>());
                    } else if (c["sdpMLineIndex"].is_number_integer()) {
                        pc->set_sdpmlineindex(std::to_string(c["sdpMLineIndex"].get<int>()));
                    }
                }
                pc->set_candidate(c.value("candidate", ""));
            }
        }
        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::SimpleReply rep;
        auto st = stub->OnSessionSignaling(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handleMediaStreamControl(const json& reqId, const json& data)
    {
        std::string pid, mediaHubEp;
        if (!getSessionInfo(pid, mediaHubEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::media_hub::ControlRequest req;
        req.set_endpointid(pid);
        req.set_targetid(data.value("id", ""));
        req.set_command(data.dump());
        framedag::SimpleReply rep;
        auto st = stub->MediaStreamControl(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    void handleMediaSubscriptionControl(const json& reqId, const json& data)
    {
        std::string pid, mediaHubEp;
        if (!getSessionInfo(pid, mediaHubEp)) {
            sendError(reqId, "not logged in");
            return;
        }
        auto stub = m_owner->mediaHubStub(mediaHubEp);
        grpc::ClientContext ctx;
        framedag::media_hub::ControlRequest req;
        req.set_endpointid(pid);
        req.set_targetid(data.value("id", ""));
        req.set_command(data.dump());
        framedag::SimpleReply rep;
        auto st = stub->MediaSubscriptionControl(&ctx, req, &rep);
        if (!st.ok()) {
            sendError(reqId, st.error_message());
            return;
        }
        sendReply(reqId, json::object());
    }

    std::mutex m_connMutex;
    crow::websocket::connection* m_conn = nullptr;
    std::atomic<bool> m_closed{false};
    std::atomic<bool> m_activeGaugeDecremented{false};

    std::mutex m_stateMutex;
    bool m_loggedIn = false;
    std::string m_endpointId;
    std::string m_sessionId;
    std::string m_user;
    std::string m_role;
    std::string m_mediaHubEndpoint;
    std::unique_ptr<grpc::ClientContext> m_notifyCtx;
    std::jthread m_notifyThread;

    PortalServer* m_owner;
};

namespace {

struct PortalHttpMiddleware {
    using Handler = std::function<void(const crow::request&, crow::response&)>;
    struct context {};

    Handler handler;
    Handler afterHandler;

    PortalHttpMiddleware(Handler h = {}, Handler after = {})
        : handler(std::move(h))
        , afterHandler(std::move(after))
    {
    }

    void before_handle(crow::request& req, crow::response& res, context&)
    {
        if (!handler || req.upgrade) {
            return;
        }
        handler(req, res);
        if (!res.is_completed()) {
            res.end();
        }
    }

    void after_handle(crow::request& req, crow::response& res, context&)
    {
        if (afterHandler) {
            afterHandler(req, res);
        }
    }
};

} // namespace

// ---------- PortalServer::Impl ----------

struct PortalServer::Impl {
    using App = crow::App<PortalHttpMiddleware>;

    Impl(PortalServer* owner, const PortalConfig& config)
        : m_owner(owner)
    {
        std::optional<asio::ssl::context> tlsCtx;
        if (!config.tlsCertFile.empty() && !config.tlsKeyFile.empty()) {
            tlsCtx.emplace(asio::ssl::context::tls_server);
            tlsCtx->set_options(asio::ssl::context::default_workarounds |
                                asio::ssl::context::no_sslv2 |
                                asio::ssl::context::no_sslv3 |
                                asio::ssl::context::single_dh_use);
            tlsCtx->use_certificate_chain_file(config.tlsCertFile);
            tlsCtx->use_private_key_file(config.tlsKeyFile, asio::ssl::context::pem);
        }

        m_app = std::make_unique<App>(
            PortalHttpMiddleware{
                [this](const crow::request& crowReq, crow::response& crowRes) {
                    try {
                        const http::HttpRequest req = framedag_net::crow_bridge::fromCrow(crowReq);
                        const http::HttpResponse res = handleHttpRequest(req);
                        framedag_net::crow_bridge::toCrow(res, crowRes);
                    } catch (const std::exception& ex) {
                        ELOG_ERROR("Portal HTTP request failed: %s", ex.what());
                        http::HttpResponse err{http::Status::internal_server_error, 11};
                        err.set(http::Field::content_type, "application/json");
                        err.body() = json{{"error", ex.what()}}.dump();
                        framedag_net::crow_bridge::toCrow(err, crowRes);
                    }
                },
                [this](const crow::request& crowReq, crow::response& crowRes) {
                    handleOptionsPreflight(crowReq, crowRes);
                },
            });

        if (tlsCtx) {
            m_tlsEnabled = true;
            m_app->ssl(std::move(*tlsCtx));
        }

        auto& app = *m_app;
        app.loglevel(crow::LogLevel::Warning)
            .bindaddr(config.wsIp)
            .port(config.wsPort)
            .concurrency(4)
            .signal_clear();

        CROW_ROUTE(app, "/<path>").methods(crow::HTTPMethod::Get, crow::HTTPMethod::Post,
                                          crow::HTTPMethod::Put, crow::HTTPMethod::Patch,
                                          crow::HTTPMethod::Delete)
            ([](const crow::request&, crow::response& res, std::string) {
                res.code = 404;
                res.end();
            });
        CROW_CATCHALL_ROUTE(app)([](const crow::request&, crow::response& res) {
            res.code = 404;
            res.end();
        });

        CROW_WEBSOCKET_ROUTE(app, "/")
            .onopen([this](crow::websocket::connection& conn) {
                auto session = std::make_shared<WsSession>(m_owner);
                session->attachConnection(&conn);
                {
                    std::scoped_lock lock(m_wsMutex);
                    m_connections[&conn] = session;
                }
                m_owner->registerSession(session);
            })
            .onmessage([this](crow::websocket::connection& conn,
                              const std::string& payload,
                              bool isBinary) {
                std::shared_ptr<WsSession> session;
                {
                    std::scoped_lock lock(m_wsMutex);
                    const auto it = m_connections.find(&conn);
                    if (it != m_connections.end()) {
                        session = it->second;
                    }
                }
                if (session) {
                    session->onMessage(payload, isBinary);
                }
            })
            .onclose([this](crow::websocket::connection& conn,
                            const std::string& /*reason*/,
                            uint16_t /*code*/) {
                std::shared_ptr<WsSession> session;
                {
                    std::scoped_lock lock(m_wsMutex);
                    const auto it = m_connections.find(&conn);
                    if (it != m_connections.end()) {
                        session = std::move(it->second);
                        m_connections.erase(it);
                    }
                }
                if (session) {
                    session->onClosed();
                }
            });
    }

    ~Impl()
    {
        stop();
    }

    bool start()
    {
        m_started = true;
        m_future = m_app->run_async();
        if (m_app->wait_for_server_start(std::chrono::milliseconds(3000)) ==
            std::cv_status::timeout) {
            stop();
            return false;
        }
        return true;
    }

    void stop()
    {
        if (!m_started) {
            return;
        }
        m_started = false;
        m_app->stop();
        if (m_future.valid()) {
            m_future.wait();
        }
        std::scoped_lock lock(m_wsMutex);
        m_connections.clear();
    }

    [[nodiscard]] bool tlsEnabled() const noexcept { return m_tlsEnabled; }
    [[nodiscard]] uint16_t port() const noexcept { return m_app->port(); }

private:
    http::HttpResponse handleHttpRequest(const http::HttpRequest& req)
    {
        if (WhipWhepHandler::isWhipWhepTarget(std::string(req.target()))) {
            if (req.method() == http::verb::options) {
                return WhipWhepHandler::optionsResponse(req.version());
            }
            return m_owner->m_whipWhep->handleRequest(req);
        }

        if (req.target() == "/metrics") {
            http::HttpResponse res{http::status::ok, req.version()};
            res.set(http::field::content_type,
                    "text/plain; version=0.0.4; charset=utf-8");
            res.body() = framedag_base::MetricsRegistry::instance().renderPrometheus();
            return res;
        }
        if (req.target() == "/health") {
            http::HttpResponse res{http::status::ok, req.version()};
            res.set(http::field::content_type, "application/json");
            res.body() = R"({"status":"ok"})";
            return res;
        }
        http::HttpResponse res{http::status::upgrade_required, req.version()};
        res.set(http::field::content_type, "application/json");
        res.body() = R"({"error":"WebSocket upgrade required"})";
        return res;
    }

    void handleOptionsPreflight(const crow::request& crowReq, crow::response& crowRes)
    {
        if (crowReq.method != crow::HTTPMethod::Options ||
            !WhipWhepHandler::isWhipWhepTarget(crowReq.raw_url)) {
            return;
        }
        const http::HttpRequest req = framedag_net::crow_bridge::fromCrow(crowReq);
        const http::HttpResponse res = WhipWhepHandler::optionsResponse(req.version());
        crowRes.code = static_cast<int>(res.status());
        for (const auto& [name, value] : res.headers().entries()) {
            crowRes.add_header(name, value);
        }
    }

    PortalServer* m_owner;
    std::unique_ptr<App> m_app;
    std::future<void> m_future;
    bool m_started = false;
    bool m_tlsEnabled = false;
    std::mutex m_wsMutex;
    std::unordered_map<crow::websocket::connection*, std::shared_ptr<WsSession>> m_connections;
};

// ---------- PortalServer ----------

PortalServer::PortalServer(PortalConfig config)
    : m_config(std::move(config))
    , m_whipWhep(std::make_unique<WhipWhepHandler>(this))
{
}

PortalServer::~PortalServer()
{
    stop();
}

bool PortalServer::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return true;
    }

    framedag_auth::JwksClient::Options jwksOpts;
    jwksOpts.staticJwksJson = m_config.staticJwksJson;
    jwksOpts.tlsVerify = m_config.managementApiTlsVerify;
    if (!m_config.jwksUri.empty()) {
        jwksOpts.jwksUri = m_config.jwksUri;
    } else if (!m_config.managementApiAddress.empty()) {
        std::string addr = m_config.managementApiAddress;
        if (!addr.starts_with("http://") && !addr.starts_with("https://")) {
            addr = (m_config.managementApiTls ? "https://" : "http://") + addr;
        }
        while (!addr.empty() && addr.back() == '/') addr.pop_back();
        jwksOpts.jwksUri = addr + "/.well-known/jwks.json";
    }
    m_jwksClient = std::make_unique<framedag_auth::JwksClient>(std::move(jwksOpts));

    try {
        m_impl = std::make_unique<Impl>(this, m_config);
        if (!m_impl->start()) {
            ELOG_ERROR("Failed to start Portal WebSocket server %s:%u",
                       m_config.wsIp.c_str(), m_config.wsPort);
            m_impl.reset();
            m_running.store(false, std::memory_order_release);
            return false;
        }
        m_tlsEnabled.store(m_impl->tlsEnabled(), std::memory_order_release);
        m_listeningPort.store(m_impl->port(), std::memory_order_release);
    } catch (const std::exception& ex) {
        ELOG_ERROR("Failed to start Portal WebSocket server %s:%u: %s",
                   m_config.wsIp.c_str(), m_config.wsPort, ex.what());
        m_impl.reset();
        m_tlsEnabled.store(false, std::memory_order_release);
        m_listeningPort.store(0, std::memory_order_release);
        m_running.store(false, std::memory_order_release);
        return false;
    }

    ELOG_INFO("PortalServer listening on %s://%s:%u",
              isTlsEnabled() ? "wss" : "ws",
              m_config.wsIp.c_str(), listeningPort());
    return true;
}

void PortalServer::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    std::vector<std::shared_ptr<WsSession>> active;
    {
        std::scoped_lock lock(m_sessionMutex);
        for (auto& w : m_sessions) {
            if (auto s = w.lock()) {
                active.push_back(std::move(s));
            }
        }
        m_sessions.clear();
    }
    for (auto& s : active) {
        s->closeFromServer();
    }
    active.clear();

    if (m_impl) {
        m_impl->stop();
        m_impl.reset();
    }
    m_tlsEnabled.store(false, std::memory_order_release);
    m_listeningPort.store(0, std::memory_order_release);
    unregisterFromCluster();
}

void PortalServer::registerSession(const std::shared_ptr<WsSession>& session)
{
    std::scoped_lock lock(m_sessionMutex);
    m_sessions.push_back(session);
}

void PortalServer::cleanupClosedSessions()
{
    std::scoped_lock lock(m_sessionMutex);
    std::erase_if(m_sessions, [](const std::weak_ptr<WsSession>& w) { return w.expired(); });
}

std::string PortalServer::nextEndpointId()
{
    return "p_" + std::to_string(m_idCounter.fetch_add(1, std::memory_order_relaxed));
}

std::string PortalServer::nextSessionId(const std::string& prefix)
{
    return prefix + std::to_string(m_idCounter.fetch_add(1, std::memory_order_relaxed));
}

std::shared_ptr<grpc::Channel> PortalServer::getOrCreateChannel(const std::string& endpoint)
{
    std::scoped_lock lock(m_grpcMutex);
    auto it = m_channels.find(endpoint);
    if (it != m_channels.end()) {
        return it->second;
    }
    auto ch = grpc::CreateChannel(endpoint, grpc::InsecureChannelCredentials());
    m_channels[endpoint] = ch;
    return ch;
}

framedag::cluster_manager::ClusterManager::Stub* PortalServer::clusterStub()
{
    if (m_config.clusterManagerAddress.empty()) {
        return nullptr;
    }
    std::scoped_lock lock(m_grpcMutex);
    if (!m_clusterStub) {
        auto ch = grpc::CreateChannel(
            m_config.clusterManagerAddress, grpc::InsecureChannelCredentials());
        m_channels[m_config.clusterManagerAddress] = ch;
        m_clusterStub = framedag::cluster_manager::ClusterManager::NewStub(ch);
    }
    return m_clusterStub.get();
}

std::unique_ptr<framedag::media_hub::MediaHub::Stub> PortalServer::mediaHubStub(
    const std::string& endpoint)
{
    return framedag::media_hub::MediaHub::NewStub(getOrCreateChannel(endpoint));
}

bool PortalServer::registerWithCluster(std::string& errorOut)
{
    if (m_config.clusterManagerAddress.empty()) {
        errorOut = "cluster manager not configured";
        return false;
    }
    if (m_workerClient && m_workerClient->isJoined()) {
        return true;
    }
    framedag_cluster::ClusterWorkerClient::Config wc;
    wc.clusterManagerAddress = m_config.clusterManagerAddress;
    wc.workerId = m_config.workerId;
    wc.purpose = "portal";
    wc.ip = m_config.advertiseIp.empty() ? m_config.wsIp : m_config.advertiseIp;
    wc.port = static_cast<int>(listeningPort());
    wc.ssl = isTlsEnabled();
    wc.maxLoad = 1.0;
    wc.loadProvider = [this]() {
        std::scoped_lock lock(m_sessionMutex);
        const double load = static_cast<double>(m_sessions.size()) / 1000.0;
        return load > 1.0 ? 1.0 : load;
    };
    m_workerClient = std::make_unique<framedag_cluster::ClusterWorkerClient>(std::move(wc));
    if (!m_workerClient->start(&errorOut)) {
        m_workerClient->stop();
        m_workerClient.reset();
        return false;
    }
    return true;
}

void PortalServer::unregisterFromCluster()
{
    if (m_workerClient) {
        m_workerClient->stop();
        m_workerClient.reset();
    }
}

std::string PortalServer::resolveMediaHubEndpoint(const std::string& sessionId,
                                                    std::string& errorOut)
{
    if (auto* stub = clusterStub()) {
        grpc::ClientContext ctx;
        framedag::cluster_manager::ScheduleRequest req;
        req.set_purpose("media_hub");
        req.set_task(sessionId);
        req.set_reservetime(60000);
        framedag::cluster_manager::JoinInfo rep;
        auto st = stub->Schedule(&ctx, req, &rep);
        if (st.ok()) {
            const int port = rep.info().grpcport() > 0 ? rep.info().grpcport() : rep.info().port();
            if (!rep.info().ip().empty() && port > 0) {
                return rep.info().ip() + ":" + std::to_string(port);
            }
        }
        errorOut = st.error_message();
    }
    if (!m_config.mediaHubAddress.empty()) {
        errorOut.clear();
        return m_config.mediaHubAddress;
    }
    if (errorOut.empty()) {
        errorOut = "no MediaHub agent available";
    }
    return "";
}

bool PortalServer::verifyToken(const std::string& token,
                               std::string& sessionIdOut,
                               std::string& userOut,
                               std::string& roleOut,
                               std::string& errorOut)
{
    if (!m_jwksClient) {
        errorOut = "JWKS verifier not initialized";
        return false;
    }

    // 1. Local stateless Ed25519 JWT verification via cached JWKS
    framedag_auth::JwtVerifyOptions opts;
    opts.expectedIssuer = m_config.jwtIssuer;
    json payload;
    if (!m_jwksClient->verifyJwt(token, opts, payload, errorOut)) {
        return false;
    }

    // Extract standard MediaSession JWT claims (LiveKit-style video grant)
    if (payload.contains("video") && payload["video"].is_object()) {
        const auto& video = payload["video"];
        sessionIdOut = video.value("session", "");
        roleOut = video.value("role", "presenter");
    } else {
        sessionIdOut = payload.value("session", "");
        roleOut = payload.value("role", "presenter");
    }
    userOut = payload.value("sub", "");
    if (sessionIdOut.empty() || userOut.empty()) {
        errorOut = "JWT missing session or sub claim";
        return false;
    }

    // 2. Optional one-time consumption check via authenticated internal endpoint
    if (!m_config.managementApiAddress.empty() && m_config.enforceOneTimeToken) {
        std::string addr = m_config.managementApiAddress;
        bool useTls = m_config.managementApiTls;
        if (addr.starts_with("https://")) {
            useTls = true;
            addr = addr.substr(8);
        } else if (addr.starts_with("http://")) {
            addr = addr.substr(7);
        }
        std::string host;
        uint16_t port = 0;
        if (!splitHostPort(addr, host, port)) {
            errorOut = "invalid management_api address";
            return false;
        }
        const std::string url = std::string(useTls ? "https://" : "http://") + host +
                                ":" + std::to_string(port) + "/internal/tokens/consume";
        try {
            ix::HttpClient client;
            ix::SocketTLSOptions tls;
            tls.tls = true;
            tls.caFile = m_config.managementApiTlsVerify ? "SYSTEM" : "NONE";
            client.setTLSOptions(tls);

            auto args = client.createRequest();
            args->connectTimeout = 4;
            args->transferTimeout = 4;
            args->compress = false;
            args->extraHeaders["Accept"] = "application/json";
            args->extraHeaders["Content-Type"] = "application/json";
            if (!m_config.internalToken.empty()) {
                args->extraHeaders["Authorization"] = "Bearer " + m_config.internalToken;
            }
            const auto res = client.post(url, json{{"token", token}}.dump(), args);
            if (!res || res->errorCode != ix::HttpErrorCode::Ok) {
                errorOut = std::string("token consumption error: ") +
                           (res && !res->errorMsg.empty() ? res->errorMsg : "request failed");
                return false;
            }

            if (res->statusCode != 200) {
                auto errJson = json::parse(res->body, nullptr, false);
                if (!errJson.is_discarded() && errJson.contains("error")) {
                    if (errJson["error"].is_string()) {
                        errorOut = errJson["error"].get<std::string>();
                    } else if (errJson["error"].is_object()) {
                        errorOut = errJson["error"].value("message", "token consumption rejected");
                    } else {
                        errorOut = "token consumption rejected";
                    }
                } else {
                    errorOut = "token consumption rejected";
                }
                return false;
            }
            auto body = json::parse(res->body, nullptr, false);
            if (!body.is_discarded() && body.is_object()) {
                sessionIdOut = body.value("session", sessionIdOut);
                userOut = body.value("user", userOut);
                roleOut = body.value("role", roleOut);
            }
            return true;
        } catch (const std::exception& ex) {
            errorOut = std::string("token consumption error: ") + ex.what();
            return false;
        }
    }

    return true;
}

std::string PortalServer::makeReconnectionTicket(const std::string& endpointId)
{
    const int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
    json payload = {
        {"iss", "framedag-portal"},
        {"sub", endpointId},
        {"type", "reconnect"},
        {"iat", nowSec},
        {"nbf", nowSec},
        {"exp", nowSec + m_config.reconnectionTicketLifetimeSec},
    };
    return framedag_auth::signJwtHs256(payload, m_config.reconnectionTicketKey);
}

bool PortalServer::verifyReconnectionTicket(const std::string& ticketJwt,
                                            std::string& endpointIdOut,
                                            std::string& errorOut)
{
    framedag_auth::JwtVerifyOptions opts;
    opts.expectedIssuer = "framedag-portal";
    opts.expectedType = "reconnect";
    json payload;
    if (!framedag_auth::verifyJwtHs256(ticketJwt, m_config.reconnectionTicketKey, opts, payload, errorOut)) {
        return false;
    }
    endpointIdOut = payload.value("sub", "");
    if (endpointIdOut.empty()) {
        errorOut = "reconnection ticket missing sub claim";
        return false;
    }
    return true;
}

void PortalServer::saveTicketSession(const std::string& endpointId,
                                     const std::string& sessionId,
                                     const std::string& user,
                                     const std::string& role,
                                     const std::string& mediaHubEndpoint)
{
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    TicketSessionRecord rec;
    rec.sessionId = sessionId;
    rec.user = user;
    rec.role = role;
    rec.mediaHubEndpoint = mediaHubEndpoint;
    rec.expiresAtMs = nowMs + static_cast<int64_t>(m_config.reconnectionTicketLifetimeSec) * 1000;
    std::scoped_lock lock(m_ticketMutex);
    m_ticketSessions[endpointId] = std::move(rec);
}

std::optional<PortalServer::TicketSessionRecord> PortalServer::lookupTicketSession(
    const std::string& endpointId)
{
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::scoped_lock lock(m_ticketMutex);
    auto it = m_ticketSessions.find(endpointId);
    if (it == m_ticketSessions.end() || nowMs > it->second.expiresAtMs) {
        return std::nullopt;
    }
    return it->second;
}

} // namespace framedag_portal

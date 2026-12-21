// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "ManagementApiServer.h"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>

#include <Metrics.h>

#include "MAuth.h"

namespace owt_mgmt {

DEFINE_LOGGER(ManagementApiServer, "owt.ManagementApiServer");

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace ssl = boost::asio::ssl;
using tcp = boost::asio::ip::tcp;
using json = nlohmann::json;

std::vector<std::string> splitPath(const std::string& target, std::string& queryOut)
{
    const size_t qpos = target.find('?');
    const std::string pathOnly = (qpos == std::string::npos) ? target : target.substr(0, qpos);
    queryOut = (qpos == std::string::npos) ? "" : target.substr(qpos + 1);

    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos < pathOnly.size()) {
        const size_t slash = pathOnly.find('/', pos);
        const std::string seg =
            (slash == std::string::npos) ? pathOnly.substr(pos) : pathOnly.substr(pos, slash - pos);
        if (!seg.empty()) {
            parts.push_back(seg);
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    return parts;
}

int parseQueryInt(const std::string& query, const std::string& key, int defaultVal)
{
    const std::string needle = key + "=";
    size_t pos = 0;
    while (pos < query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string kv =
            (amp == std::string::npos) ? query.substr(pos) : query.substr(pos, amp - pos);
        if (kv.rfind(needle, 0) == 0) {
            const int v = std::atoi(kv.substr(needle.size()).c_str());
            return v > 0 ? v : defaultVal;
        }
        if (amp == std::string::npos) {
            break;
        }
        pos = amp + 1;
    }
    return defaultVal;
}

std::optional<std::string> readTextFile(const std::string& path)
{
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return std::nullopt;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

} // namespace

class ManagementApiServer::HttpSession
    : public std::enable_shared_from_this<ManagementApiServer::HttpSession> {
public:
    HttpSession(tcp::socket socket, ManagementApiServer* owner)
        : m_stream(std::move(socket))
        , m_owner(owner)
    {
    }

    void run()
    {
        doRead();
    }

private:
    void doRead()
    {
        m_req = {};
        http::async_read(
            m_stream, m_buffer, m_req,
            [self = shared_from_this()](beast::error_code ec, std::size_t) {
                if (ec) {
                    return;
                }
                auto res = std::make_shared<HttpResponse>(self->m_owner->handleRequest(self->m_req));
                res->keep_alive(false);
                http::async_write(
                    self->m_stream, *res,
                    [self, res](beast::error_code, std::size_t) {
                        beast::error_code sec;
                        self->m_stream.socket().shutdown(tcp::socket::shutdown_send, sec);
                    });
            });
    }

    beast::tcp_stream m_stream;
    beast::flat_buffer m_buffer;
    HttpRequest m_req;
    ManagementApiServer* m_owner;
};

class ManagementApiServer::SslHttpSession
    : public std::enable_shared_from_this<ManagementApiServer::SslHttpSession> {
public:
    SslHttpSession(tcp::socket socket, ssl::context& ctx, ManagementApiServer* owner)
        : m_stream(std::move(socket), ctx)
        , m_owner(owner)
    {
    }

    void run()
    {
        m_stream.async_handshake(
            ssl::stream_base::server,
            [self = shared_from_this()](beast::error_code ec) {
                if (ec) {
                    return;
                }
                self->doRead();
            });
    }

private:
    void doRead()
    {
        m_req = {};
        http::async_read(
            m_stream, m_buffer, m_req,
            [self = shared_from_this()](beast::error_code ec, std::size_t) {
                if (ec) {
                    return;
                }
                auto res = std::make_shared<HttpResponse>(self->m_owner->handleRequest(self->m_req));
                res->keep_alive(false);
                http::async_write(
                    self->m_stream, *res,
                    [self, res](beast::error_code, std::size_t) {
                        self->m_stream.async_shutdown(
                            [self](beast::error_code) {});
                    });
            });
    }

    beast::ssl_stream<beast::tcp_stream> m_stream;
    beast::flat_buffer m_buffer;
    HttpRequest m_req;
    ManagementApiServer* m_owner;
};

ManagementApiServer::ManagementApiServer(ManagementApiConfig config)
    : m_config(std::move(config))
{
}

ManagementApiServer::~ManagementApiServer()
{
    stop();
}

bool ManagementApiServer::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return true;
    }

    if (!m_store.open(m_config.dbPath)) {
        ELOG_ERROR("Failed to open SQLite database at %s", m_config.dbPath.c_str());
        m_running.store(false, std::memory_order_release);
        return false;
    }
    m_store.ensureDefaultService(
        m_config.defaultServiceId, m_config.defaultServiceId, m_config.defaultServiceKey);

    if (!m_config.tlsCertFile.empty() && !m_config.tlsKeyFile.empty()) {
        try {
            auto ctx = std::make_unique<ssl::context>(ssl::context::tls_server);
            ctx->set_options(ssl::context::default_workarounds |
                             ssl::context::no_sslv2 |
                             ssl::context::no_sslv3 |
                             ssl::context::single_dh_use);
            ctx->use_certificate_chain_file(m_config.tlsCertFile);
            ctx->use_private_key_file(m_config.tlsKeyFile, ssl::context::pem);
            m_sslCtx = std::move(ctx);
        } catch (const std::exception& ex) {
            ELOG_ERROR("Failed to configure HTTPS TLS context: %s", ex.what());
            m_store.close();
            m_running.store(false, std::memory_order_release);
            return false;
        }
    }

    try {
        const auto addr = boost::asio::ip::make_address(m_config.httpIp);
        const tcp::endpoint ep(addr, m_config.httpPort);
        m_acceptor = std::make_unique<tcp::acceptor>(m_ioc);
        m_acceptor->open(ep.protocol());
        m_acceptor->set_option(boost::asio::socket_base::reuse_address(true));
        m_acceptor->bind(ep);
        m_acceptor->listen(boost::asio::socket_base::max_listen_connections);
        m_listeningPort.store(m_acceptor->local_endpoint().port(), std::memory_order_release);
    } catch (const std::exception& ex) {
        ELOG_ERROR("Failed to bind Management API HTTP server %s:%u: %s",
                   m_config.httpIp.c_str(), m_config.httpPort, ex.what());
        m_acceptor.reset();
        m_sslCtx.reset();
        m_store.close();
        m_running.store(false, std::memory_order_release);
        return false;
    }

    doAccept();
    m_ioThread = std::thread([this] { m_ioc.run(); });
    ELOG_INFO("ManagementApiServer listening on %s://%s:%u (db=%s, demo=%s)",
              m_sslCtx ? "https" : "http",
              m_config.httpIp.c_str(),
              listeningPort(),
              m_config.dbPath.c_str(),
              m_config.demoDir.c_str());
    return true;
}

void ManagementApiServer::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (m_acceptor) {
        boost::system::error_code ec;
        m_acceptor->close(ec);
    }
    m_ioc.stop();
    if (m_ioThread.joinable()) {
        m_ioThread.join();
    }
    m_acceptor.reset();
    m_sslCtx.reset();
    m_store.close();
}

void ManagementApiServer::doAccept()
{
    if (!m_running.load(std::memory_order_acquire) || !m_acceptor) {
        return;
    }
    m_acceptor->async_accept([this](boost::system::error_code ec, tcp::socket socket) {
        if (!ec) {
            if (m_sslCtx) {
                std::make_shared<SslHttpSession>(std::move(socket), *m_sslCtx, this)->run();
            } else {
                std::make_shared<HttpSession>(std::move(socket), this)->run();
            }
        }
        if (m_running.load(std::memory_order_acquire)) {
            doAccept();
        }
    });
}

void ManagementApiServer::applyCorsHeaders(HttpResponse& res)
{
    res.set(http::field::access_control_allow_origin, "*");
    res.set(http::field::access_control_allow_methods, "GET, POST, PUT, PATCH, DELETE, OPTIONS");
    res.set(http::field::access_control_allow_headers, "Content-Type, Authorization");
}

ManagementApiServer::HttpResponse ManagementApiServer::jsonResponse(
    http::status status, const json& body, unsigned version)
{
    HttpResponse res{status, version};
    res.set(http::field::content_type, "application/json");
    applyCorsHeaders(res);
    res.body() = body.dump();
    res.prepare_payload();
    return res;
}

ManagementApiServer::HttpResponse ManagementApiServer::textResponse(
    http::status status, const std::string& body, unsigned version, const std::string& contentType)
{
    HttpResponse res{status, version};
    res.set(http::field::content_type, contentType);
    applyCorsHeaders(res);
    res.body() = body;
    res.prepare_payload();
    return res;
}

ManagementApiServer::HttpResponse ManagementApiServer::authErrorResponse(unsigned version)
{
    HttpResponse res{http::status::unauthorized, version};
    res.set(http::field::www_authenticate, "MAuth realm=\"http://marte3.dit.upm.es\"");
    res.set(http::field::content_type, "application/json");
    applyCorsHeaders(res);
    res.body() = json{{"error", {{"code", 1101}, {"message", "Authentication failed"}}}}.dump();
    res.prepare_payload();
    return res;
}

std::optional<ServiceRecord> ManagementApiServer::authenticate(const HttpRequest& req)
{
    auto it = req.find(http::field::authorization);
    if (it == req.end()) {
        return std::nullopt;
    }
    auto params = parseMAuthHeader(std::string(it->value()));
    if (!params) {
        return std::nullopt;
    }
    auto svc = m_store.getService(params->serviceId);
    if (!svc) {
        return std::nullopt;
    }
    if (!verifyClientSignature(*params, svc->key)) {
        return std::nullopt;
    }
    return svc;
}

std::shared_ptr<grpc::Channel> ManagementApiServer::getOrCreateChannel(const std::string& endpoint)
{
    std::lock_guard<std::mutex> lock(m_grpcMutex);
    auto it = m_channels.find(endpoint);
    if (it != m_channels.end()) {
        return it->second;
    }
    auto ch = grpc::CreateChannel(endpoint, grpc::InsecureChannelCredentials());
    m_channels[endpoint] = ch;
    return ch;
}

owt::cluster_manager::ClusterManager::Stub* ManagementApiServer::clusterStub()
{
    if (m_config.clusterManagerAddress.empty()) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(m_grpcMutex);
    if (!m_clusterStub) {
        auto ch = grpc::CreateChannel(
            m_config.clusterManagerAddress, grpc::InsecureChannelCredentials());
        m_channels[m_config.clusterManagerAddress] = ch;
        m_clusterStub = owt::cluster_manager::ClusterManager::NewStub(ch);
    }
    return m_clusterStub.get();
}

std::unique_ptr<owt::conference_agent::ConferenceAgent::Stub> ManagementApiServer::conferenceStub(
    const std::string& endpoint)
{
    return owt::conference_agent::ConferenceAgent::NewStub(getOrCreateChannel(endpoint));
}

std::string ManagementApiServer::resolveConferenceEndpoint(const std::string& roomId,
                                                           bool scheduleIfMissing)
{
    if (auto* cm = clusterStub()) {
        grpc::ClientContext ctx;
        owt::cluster_manager::TaskRequest req;
        req.set_purpose("conference");
        req.set_task(roomId);
        owt::SimpleReply rep;
        if (cm->GetScheduled(&ctx, req, &rep).ok() && !rep.message().empty()) {
            grpc::ClientContext actx;
            owt::cluster_manager::TaskRequest areq;
            areq.set_id(rep.message());
            owt::cluster_manager::JoinInfo info;
            if (cm->GetWorkerAttr(&actx, areq, &info).ok()) {
                const int port =
                    info.info().grpcport() > 0 ? info.info().grpcport() : info.info().port();
                if (!info.info().ip().empty() && port > 0) {
                    return info.info().ip() + ":" + std::to_string(port);
                }
            }
        }
        if (scheduleIfMissing) {
            grpc::ClientContext sctx;
            owt::cluster_manager::ScheduleRequest sreq;
            sreq.set_purpose("conference");
            sreq.set_task(roomId);
            sreq.set_reservetime(60000);
            owt::cluster_manager::JoinInfo info;
            if (cm->Schedule(&sctx, sreq, &info).ok()) {
                const int port =
                    info.info().grpcport() > 0 ? info.info().grpcport() : info.info().port();
                if (!info.info().ip().empty() && port > 0) {
                    return info.info().ip() + ":" + std::to_string(port);
                }
            }
        }
    }
    return m_config.conferenceAddress;
}

std::string ManagementApiServer::resolvePortalHost(const std::string& roomId,
                                                   const json& preference,
                                                   bool& secureOut)
{
    secureOut = m_config.portalSecure;
    if (auto* cm = clusterStub()) {
        grpc::ClientContext ctx;
        owt::cluster_manager::ScheduleRequest req;
        req.set_purpose("portal");
        req.set_task(roomId);
        req.set_reservetime(60000);
        if (preference.is_object()) {
            if (preference.contains("region") && preference["region"].is_string()) {
                req.mutable_preference()->set_region(preference["region"].get<std::string>());
            }
            if (preference.contains("isp") && preference["isp"].is_string()) {
                req.mutable_preference()->set_isp(preference["isp"].get<std::string>());
            }
        }
        owt::cluster_manager::JoinInfo info;
        if (cm->Schedule(&ctx, req, &info).ok()) {
            const int port = info.info().port() > 0 ? info.info().port() : info.info().grpcport();
            if (!info.info().ip().empty() && port > 0) {
                secureOut = info.info().ssl();
                return info.info().ip() + ":" + std::to_string(port);
            }
        }
    }
    return m_config.portalHost;
}

json ManagementApiServer::participantToJson(const owt::conference_agent::Participant& p)
{
    json j = {
        {"id", p.id()},
        {"user", p.user()},
        {"role", p.role()},
    };
    if (p.has_permission()) {
        j["permission"] = {
            {"publish", {{"audio", p.permission().publish().audio()},
                         {"video", p.permission().publish().video()}}},
            {"subscribe", {{"audio", p.permission().subscribe().audio()},
                           {"video", p.permission().subscribe().video()}}},
        };
    }
    return j;
}

json ManagementApiServer::streamToJson(const owt::conference_agent::Stream& s)
{
    json tracks = json::array();
    for (const auto& t : s.media().tracks()) {
        json tj = {
            {"id", t.id()},
            {"type", t.type()},
            {"status", t.status()},
            {"mid", t.mid()},
        };
        if (t.has_format()) {
            tj["format"] = {{"codec", t.format().codec()}};
        }
        tracks.push_back(std::move(tj));
    }
    json inViews = json::array();
    for (const auto& v : s.info().inviews()) {
        inViews.push_back(v);
    }
    return json{
        {"id", s.id()},
        {"type", s.type()},
        {"media", {{"tracks", tracks}}},
        {"info", {{"owner", s.info().owner()},
                  {"type", s.info().type()},
                  {"inViews", inViews},
                  {"label", s.info().label()}}},
    };
}

ManagementApiServer::HttpResponse ManagementApiServer::handleRequest(const HttpRequest& req)
{
    const unsigned ver = req.version();
    const auto method = req.method();
    std::string query;
    const auto parts = splitPath(std::string(req.target()), query);

    owt_base::MetricsRegistry::instance().incrementCounter(
        "owt_mgmt_http_requests_total", 1.0, "Total HTTP requests handled by owt_management_api");

    // CORS preflight for browser clients
    if (method == http::verb::options) {
        HttpResponse res{http::status::no_content, ver};
        applyCorsHeaders(res);
        res.prepare_payload();
        return res;
    }

    // Optional single-file browser demo serving
    if (method == http::verb::get && !m_config.demoDir.empty() &&
        (parts.empty() || (parts.size() == 1 && (parts[0] == "index.html" || parts[0] == "demo")))) {
        if (std::string(req.target()).find("..") != std::string::npos) {
            return jsonResponse(http::status::forbidden, json{{"error", "forbidden"}}, ver);
        }
        std::string demoPath = m_config.demoDir;
        if (!demoPath.empty() && demoPath.back() != '/') {
            demoPath.push_back('/');
        }
        demoPath += "index.html";
        if (auto html = readTextFile(demoPath)) {
            return textResponse(http::status::ok, *html, ver, "text/html; charset=utf-8");
        }
        return jsonResponse(http::status::not_found, json{{"error", "demo index.html not found"}}, ver);
    }

    // Public Prometheus metrics
    if (method == http::verb::get && parts.size() == 1 && parts[0] == "metrics") {
        return textResponse(http::status::ok,
                            owt_base::MetricsRegistry::instance().renderPrometheus(),
                            ver,
                            "text/plain; version=0.0.4; charset=utf-8");
    }

    // Public health check
    if (method == http::verb::get && parts.size() == 1 && parts[0] == "health") {
        return jsonResponse(http::status::ok, json{{"status", "ok"}}, ver);
    }

    // Internal/portal token verification endpoint (HMAC-verified + one-time SQLite consume)
    if (method == http::verb::post && parts.size() == 3 &&
        parts[0] == "v1" && parts[1] == "tokens" && parts[2] == "verify") {
        auto body = json::parse(req.body(), nullptr, false);
        if (body.is_discarded() || !body.contains("token") || !body["token"].is_string()) {
            return jsonResponse(http::status::bad_request,
                                json{{"error", "missing token field"}}, ver);
        }
        auto verified = decodeAndVerifyToken(
            body["token"].get<std::string>(), m_config.tokenSigningKey);
        if (!verified) {
            return jsonResponse(http::status::unauthorized,
                                json{{"error", "invalid token signature"}}, ver);
        }
        auto rec = m_store.consumeToken((*verified)["tokenId"].get<std::string>());
        if (!rec) {
            return jsonResponse(http::status::unauthorized,
                                json{{"error", "token expired or already used"}}, ver);
        }
        owt_base::MetricsRegistry::instance().incrementCounter(
            "owt_mgmt_tokens_verified_total", 1.0, "Total tokens verified and consumed");
        return jsonResponse(http::status::ok,
                            json{{"tokenId", rec->id},
                                 {"service", rec->serviceId},
                                 {"room", rec->roomId},
                                 {"user", rec->user},
                                 {"role", rec->role},
                                 {"host", rec->host},
                                 {"secure", rec->secure}},
                            ver);
    }

    // All /v1/services and /v1/rooms endpoints require MAuth.
    auto service = authenticate(req);
    if (!service) {
        owt_base::MetricsRegistry::instance().incrementCounter(
            "owt_mgmt_auth_failures_total", 1.0, "Total MAuth authentication failures");
        return authErrorResponse(ver);
    }

    if (parts.size() < 2 || parts[0] != "v1") {
        return jsonResponse(http::status::not_found, json{{"error", "not found"}}, ver);
    }

    // ---------- /v1/services ----------
    if (parts[1] == "services") {
        if (parts.size() == 2 && method == http::verb::get) {
            json arr = json::array();
            for (const auto& s : m_store.listServices()) {
                arr.push_back({{"_id", s.id}, {"name", s.name}});
            }
            return jsonResponse(http::status::ok, arr, ver);
        }
        if (parts.size() == 2 && method == http::verb::post) {
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.contains("name") || !body.contains("key")) {
                return jsonResponse(http::status::bad_request,
                                    json{{"error", "name and key are required"}}, ver);
            }
            auto created = m_store.createService(
                body["name"].get<std::string>(), body["key"].get<std::string>());
            if (!created) {
                return jsonResponse(http::status::internal_server_error,
                                    json{{"error", "failed to create service"}}, ver);
            }
            return jsonResponse(http::status::ok,
                                json{{"_id", created->id},
                                     {"name", created->name},
                                     {"key", created->key}},
                                ver);
        }
        if (parts.size() == 3 && method == http::verb::get) {
            auto svc = m_store.getService(parts[2]);
            if (!svc) {
                return jsonResponse(http::status::not_found,
                                    json{{"error", "service not found"}}, ver);
            }
            return jsonResponse(http::status::ok,
                                json{{"_id", svc->id}, {"name", svc->name}}, ver);
        }
        if (parts.size() == 3 && method == http::verb::delete_) {
            if (!m_store.deleteService(parts[2])) {
                return jsonResponse(http::status::not_found,
                                    json{{"error", "service not found"}}, ver);
            }
            return textResponse(http::status::ok, "Service deleted", ver);
        }
        return jsonResponse(http::status::not_found, json{{"error", "not found"}}, ver);
    }

    // ---------- /v1/rooms ----------
    if (parts[1] == "rooms") {
        // POST /v1/rooms
        if (parts.size() == 2 && method == http::verb::post) {
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.contains("name") || !body["name"].is_string() ||
                body["name"].get<std::string>().empty()) {
                return jsonResponse(http::status::bad_request,
                                    json{{"error", "Invalid request body"}}, ver);
            }
            json options = body.contains("options") && body["options"].is_object()
                               ? body["options"]
                               : json::object();
            auto room = m_store.createRoom(service->id, body["name"].get<std::string>(), options);
            if (!room) {
                return jsonResponse(http::status::internal_server_error,
                                    json{{"error", "Create room failed"}}, ver);
            }
            owt_base::MetricsRegistry::instance().incrementCounter(
                "owt_mgmt_rooms_created_total", 1.0, "Total rooms created");
            return jsonResponse(http::status::ok, *room, ver);
        }

        // GET /v1/rooms
        if (parts.size() == 2 && method == http::verb::get) {
            const int page = parseQueryInt(query, "page", 1);
            const int perPage = parseQueryInt(query, "per_page", 50);
            json arr = json::array();
            for (const auto& r : m_store.listRooms(service->id, page, perPage)) {
                arr.push_back(r);
            }
            return jsonResponse(http::status::ok, arr, ver);
        }

        const std::string& roomId = parts[2];
        auto room = m_store.getRoom(service->id, roomId);
        if (!room) {
            return jsonResponse(http::status::not_found, json{{"error", "Room not found"}}, ver);
        }

        // /v1/rooms/:room
        if (parts.size() == 3) {
            if (method == http::verb::get) {
                return jsonResponse(http::status::ok, *room, ver);
            }
            if (method == http::verb::put) {
                auto body = json::parse(req.body(), nullptr, false);
                if (body.is_discarded() || !body.is_object()) {
                    return jsonResponse(http::status::bad_request,
                                        json{{"error", "Invalid request body"}}, ver);
                }
                auto updated = m_store.updateRoom(service->id, roomId, body);
                if (!updated) {
                    return jsonResponse(http::status::not_found,
                                        json{{"error", "Room not found"}}, ver);
                }
                return jsonResponse(http::status::ok, *updated, ver);
            }
            if (method == http::verb::delete_) {
                const std::string ep = resolveConferenceEndpoint(roomId, false);
                if (!ep.empty()) {
                    auto stub = conferenceStub(ep);
                    grpc::ClientContext ctx;
                    owt::SimpleReply rep;
                    stub->Destroy(&ctx, owt::Empty{}, &rep);
                }
                m_store.deleteRoom(service->id, roomId);
                return textResponse(http::status::ok, "Room deleted", ver);
            }
        }

        // POST /v1/rooms/:room/tokens
        if (parts.size() == 4 && parts[3] == "tokens" && method == http::verb::post) {
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.contains("user") || !body["user"].is_string() ||
                body["user"].get<std::string>().empty()) {
                return jsonResponse(http::status::bad_request,
                                    json{{"error", "user is required"}}, ver);
            }
            const std::string user = body["user"].get<std::string>();
            const std::string role = body.value("role", "presenter");
            bool roleValid = false;
            if (room->contains("roles") && (*room)["roles"].is_array()) {
                for (const auto& r : (*room)["roles"]) {
                    if (r.is_object() && r.value("role", "") == role) {
                        roleValid = true;
                        break;
                    }
                }
            }
            if (!roleValid) {
                return jsonResponse(http::status::bad_request,
                                    json{{"error", "Invalid role for room"}}, ver);
            }

            bool secure = false;
            const json pref = body.contains("preference") ? body["preference"] : json::object();
            const std::string host = resolvePortalHost(roomId, pref, secure);

            TokenRecord rec;
            rec.serviceId = service->id;
            rec.roomId = roomId;
            rec.user = user;
            rec.role = role;
            rec.host = host;
            rec.secure = secure;
            auto tokId = m_store.createToken(rec);
            if (!tokId) {
                return jsonResponse(http::status::internal_server_error,
                                    json{{"error", "Failed to create token"}}, ver);
            }
            const std::string signedTok =
                createSignedToken(*tokId, host, secure, m_config.tokenSigningKey);
            owt_base::MetricsRegistry::instance().incrementCounter(
                "owt_mgmt_tokens_issued_total", 1.0, "Total room access tokens issued");
            return textResponse(http::status::ok, signedTok, ver);
        }

        // /v1/rooms/:room/participants[/:pid]
        if (parts.size() >= 4 && parts[3] == "participants") {
            const std::string ep = resolveConferenceEndpoint(roomId, false);
            if (ep.empty()) {
                return jsonResponse(http::status::service_unavailable,
                                    json{{"error", "Conference agent unavailable"}}, ver);
            }
            auto stub = conferenceStub(ep);

            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                owt::conference_agent::ParticipantsReply rep;
                auto st = stub->GetParticipants(&ctx, owt::Empty{}, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& p : rep.result()) {
                    arr.push_back(participantToJson(p));
                }
                return jsonResponse(http::status::ok, arr, ver);
            }

            if (parts.size() == 5) {
                const std::string& pid = parts[4];
                if (method == http::verb::get) {
                    grpc::ClientContext ctx;
                    owt::conference_agent::ParticipantsReply rep;
                    auto st = stub->GetParticipants(&ctx, owt::Empty{}, &rep);
                    if (!st.ok()) {
                        return jsonResponse(http::status::internal_server_error,
                                            json{{"error", st.error_message()}}, ver);
                    }
                    for (const auto& p : rep.result()) {
                        if (p.id() == pid) {
                            return jsonResponse(http::status::ok, participantToJson(p), ver);
                        }
                    }
                    return jsonResponse(http::status::not_found,
                                        json{{"error", "Participant not found"}}, ver);
                }
                if (method == http::verb::patch) {
                    grpc::ClientContext ctx;
                    owt::conference_agent::UpdateParticipantRequest greq;
                    greq.set_participantid(pid);
                    greq.set_jsonpatch(req.body());
                    owt::conference_agent::Participant rep;
                    auto st = stub->ControlParticipant(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(
                            st.error_code() == grpc::StatusCode::NOT_FOUND
                                ? http::status::not_found
                                : http::status::internal_server_error,
                            json{{"error", st.error_message()}}, ver);
                    }
                    return jsonResponse(http::status::ok, participantToJson(rep), ver);
                }
                if (method == http::verb::delete_) {
                    grpc::ClientContext ctx;
                    owt::IdRequest greq;
                    greq.set_id(pid);
                    owt::conference_agent::Participant rep;
                    auto st = stub->DropParticipant(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(
                            st.error_code() == grpc::StatusCode::NOT_FOUND
                                ? http::status::not_found
                                : http::status::internal_server_error,
                            json{{"error", st.error_message()}}, ver);
                    }
                    return textResponse(http::status::ok, "Participant dropped", ver);
                }
            }
        }

        // /v1/rooms/:room/streams[/:sid]
        if (parts.size() >= 4 && parts[3] == "streams") {
            const std::string ep = resolveConferenceEndpoint(roomId, false);
            if (ep.empty()) {
                return jsonResponse(http::status::service_unavailable,
                                    json{{"error", "Conference agent unavailable"}}, ver);
            }
            auto stub = conferenceStub(ep);

            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                owt::conference_agent::StreamsReply rep;
                auto st = stub->GetStreams(&ctx, owt::Empty{}, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& s : rep.result()) {
                    arr.push_back(streamToJson(s));
                }
                return jsonResponse(http::status::ok, arr, ver);
            }

            if (parts.size() == 5) {
                const std::string& sid = parts[4];
                if (method == http::verb::get) {
                    grpc::ClientContext ctx;
                    owt::IdRequest greq;
                    greq.set_id(sid);
                    owt::conference_agent::Stream rep;
                    auto st = stub->GetStreamInfo(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(
                            st.error_code() == grpc::StatusCode::NOT_FOUND
                                ? http::status::not_found
                                : http::status::internal_server_error,
                            json{{"error", st.error_message()}}, ver);
                    }
                    return jsonResponse(http::status::ok, streamToJson(rep), ver);
                }
                if (method == http::verb::patch) {
                    auto ops = json::parse(req.body(), nullptr, false);
                    grpc::ClientContext ctx;
                    owt::conference_agent::ManageControlRequest greq;
                    greq.set_id(sid);
                    if (!ops.is_discarded() && ops.is_array()) {
                        for (const auto& op : ops) {
                            greq.add_commands(op.dump());
                        }
                    } else {
                        greq.add_commands(req.body());
                    }
                    owt::conference_agent::Stream rep;
                    auto st = stub->ControlStream(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(
                            st.error_code() == grpc::StatusCode::NOT_FOUND
                                ? http::status::not_found
                                : http::status::internal_server_error,
                            json{{"error", st.error_message()}}, ver);
                    }
                    return jsonResponse(http::status::ok, streamToJson(rep), ver);
                }
                if (method == http::verb::delete_) {
                    grpc::ClientContext ctx;
                    owt::IdRequest greq;
                    greq.set_id(sid);
                    owt::SimpleReply rep;
                    auto st = stub->DeleteStream(&ctx, greq, &rep);
                    if (!st.ok()) {
                        return jsonResponse(http::status::internal_server_error,
                                            json{{"error", st.error_message()}}, ver);
                    }
                    return textResponse(http::status::ok, "Stream deleted", ver);
                }
            }
        }
        // /v1/rooms/:room/recordings[/:id]
        if (parts.size() >= 4 && (parts[3] == "recordings" || parts[3] == "streaming-outs" || parts[3] == "analytics")) {
            const std::string ep = resolveConferenceEndpoint(roomId, true);
            if (ep.empty()) {
                return jsonResponse(http::status::service_unavailable,
                                    json{{"error", "Conference agent unavailable"}}, ver);
            }
            auto stub = conferenceStub(ep);
            const std::string subType = (parts[3] == "recordings") ? "recording"
                                        : (parts[3] == "streaming-outs" ? "streaming" : "analytics");

            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                owt::conference_agent::TypeRequest greq;
                greq.set_type(subType);
                owt::conference_agent::SubscriptionsReply rep;
                auto st = stub->GetSubscriptions(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& s : rep.result()) {
                    json item = {{"id", s.id()}};
                    if (s.has_storage()) item["storage"] = s.storage();
                    if (s.has_url()) item["url"] = s.url();
                    if (s.has_analytics()) item["analytics"] = s.analytics();
                    arr.push_back(std::move(item));
                }
                return jsonResponse(http::status::ok, arr, ver);
            }
            if (parts.size() == 4 && method == http::verb::post) {
                auto body = json::parse(req.body(), nullptr, false);
                if (body.is_discarded() || !body.is_object()) {
                    return jsonResponse(http::status::bad_request, json{{"error", "Invalid JSON"}}, ver);
                }
                grpc::ClientContext ctx;
                owt::conference_agent::ServerSubRequest greq;
                greq.set_roomid(roomId);
                auto* info = greq.mutable_subinfo();
                info->set_type(subType);
                if (body.contains("media") && body["media"].is_object()) {
                    const auto& m = body["media"];
                    if (m.contains("audio") && m["audio"].is_object()) {
                        info->mutable_media()->mutable_audio()->set_from(m["audio"].value("from", ""));
                    }
                    if (m.contains("video") && m["video"].is_object()) {
                        info->mutable_media()->mutable_video()->set_from(m["video"].value("from", ""));
                    }
                }
                if (body.contains("url") && body["url"].is_string()) {
                    info->mutable_connection()->set_url(body["url"].get<std::string>());
                }
                if (body.contains("container") && body["container"].is_string()) {
                    info->mutable_connection()->set_container(body["container"].get<std::string>());
                }
                if (body.contains("algorithm") && body["algorithm"].is_string()) {
                    info->mutable_connection()->set_protocol(body["algorithm"].get<std::string>());
                } else if (body.contains("protocol") && body["protocol"].is_string()) {
                    info->mutable_connection()->set_protocol(body["protocol"].get<std::string>());
                }
                owt::conference_agent::Subscription rep;
                auto st = stub->AddServerSideSubscription(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json item = {{"id", rep.id()}, {"type", subType}};
                if (rep.has_storage()) item["storage"] = rep.storage();
                if (rep.has_url()) item["url"] = rep.url();
                if (rep.has_analytics()) item["analytics"] = rep.analytics();
                return jsonResponse(http::status::ok, item, ver);
            }
            if (parts.size() == 5 && method == http::verb::delete_) {
                grpc::ClientContext ctx;
                owt::conference_agent::TypeRequest greq;
                greq.set_type(subType);
                greq.set_id(parts[4]);
                owt::conference_agent::JoinReply rep;
                auto st = stub->DeleteSubscription(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return textResponse(http::status::ok, "Subscription deleted", ver);
            }
        }

        // /v1/rooms/:room/streaming-ins
        if (parts.size() == 4 && parts[3] == "streaming-ins" && method == http::verb::post) {
            const std::string ep = resolveConferenceEndpoint(roomId, true);
            if (ep.empty()) {
                return jsonResponse(http::status::service_unavailable,
                                    json{{"error", "Conference agent unavailable"}}, ver);
            }
            auto body = json::parse(req.body(), nullptr, false);
            if (body.is_discarded() || !body.is_object() || !body.contains("url")) {
                return jsonResponse(http::status::bad_request, json{{"error", "url required"}}, ver);
            }
            grpc::ClientContext ctx;
            owt::conference_agent::StreamingInRequest greq;
            greq.set_roomid(roomId);
            greq.mutable_pubinfo()->set_type("streaming");
            greq.mutable_pubinfo()->mutable_connection()->set_url(body["url"].get<std::string>());
            if (body.contains("transportProtocol") && body["transportProtocol"].is_string()) {
                greq.mutable_pubinfo()->mutable_connection()->set_transportprotocol(
                    body["transportProtocol"].get<std::string>());
            }
            greq.mutable_pubinfo()->mutable_media()->mutable_audio()->set_codec("opus_48000_2");
            greq.mutable_pubinfo()->mutable_media()->mutable_video()->set_codec("h264");
            owt::conference_agent::Stream rep;
            auto st = conferenceStub(ep)->AddStreamingIn(&ctx, greq, &rep);
            if (!st.ok()) {
                return jsonResponse(http::status::internal_server_error,
                                    json{{"error", st.error_message()}}, ver);
            }
            return jsonResponse(http::status::ok, streamToJson(rep), ver);
        }

        // /v1/rooms/:room/sipcalls[/:id]
        if (parts.size() >= 4 && parts[3] == "sipcalls") {
            const std::string ep = resolveConferenceEndpoint(roomId, true);
            if (ep.empty()) {
                return jsonResponse(http::status::service_unavailable,
                                    json{{"error", "Conference agent unavailable"}}, ver);
            }
            auto stub = conferenceStub(ep);
            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                owt::conference_agent::SipCallsReply rep;
                auto st = stub->GetSipCalls(&ctx, owt::Empty{}, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& c : rep.result()) {
                    arr.push_back({{"id", c.id()}, {"peer", c.peer()}, {"type", c.type()}, {"input", c.input()}});
                }
                return jsonResponse(http::status::ok, arr, ver);
            }
            if (parts.size() == 4 && method == http::verb::post) {
                auto body = json::parse(req.body(), nullptr, false);
                if (body.is_discarded() || !body.is_object() || !body.contains("peer")) {
                    return jsonResponse(http::status::bad_request, json{{"error", "peer required"}}, ver);
                }
                grpc::ClientContext ctx;
                owt::conference_agent::MakeSipCallRequest greq;
                greq.set_peer(body["peer"].get<std::string>());
                greq.mutable_mediain()->set_audio(true);
                greq.mutable_mediain()->set_video(true);
                owt::conference_agent::SipCall rep;
                auto st = stub->makeSipCall(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return jsonResponse(http::status::ok,
                                    json{{"id", rep.id()}, {"peer", rep.peer()}, {"type", rep.type()}, {"input", rep.input()}}, ver);
            }
            if (parts.size() == 5 && method == http::verb::delete_) {
                grpc::ClientContext ctx;
                owt::IdRequest greq;
                greq.set_id(parts[4]);
                owt::SimpleReply rep;
                auto st = stub->endSipCall(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return textResponse(http::status::ok, "SIP call ended", ver);
            }
        }

        // /v1/rooms/:room/cascades[/:id]
        if (parts.size() >= 4 && parts[3] == "cascades") {
            const std::string ep = resolveConferenceEndpoint(roomId, true);
            if (ep.empty()) {
                return jsonResponse(http::status::service_unavailable,
                                    json{{"error", "Conference agent unavailable"}}, ver);
            }
            auto stub = conferenceStub(ep);
            if (parts.size() == 4 && method == http::verb::get) {
                grpc::ClientContext ctx;
                owt::conference_agent::CascadesReply rep;
                auto st = stub->GetCascades(&ctx, owt::Empty{}, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                json arr = json::array();
                for (const auto& c : rep.result()) {
                    arr.push_back({{"id", c.id()},
                                   {"remoteConferenceAddress", c.remoteconferenceaddress()},
                                   {"remoteStreamId", c.remotestreamid()},
                                   {"localStreamId", c.localstreamid()},
                                   {"status", c.status()}});
                }
                return jsonResponse(http::status::ok, arr, ver);
            }
            if (parts.size() == 4 && method == http::verb::post) {
                auto body = json::parse(req.body(), nullptr, false);
                if (body.is_discarded() || !body.is_object()) {
                    return jsonResponse(http::status::bad_request, json{{"error", "Invalid JSON"}}, ver);
                }
                grpc::ClientContext ctx;
                owt::conference_agent::CascadeRequest greq;
                greq.set_remoteconferenceaddress(body.value("remoteConferenceAddress", ""));
                greq.set_remoteroomid(body.value("remoteRoomId", roomId));
                greq.set_remotestreamid(body.value("remoteStreamId", ""));
                greq.set_usetls(body.value("useTls", false));
                greq.set_tlscafile(body.value("tlsCaFile", ""));
                owt::conference_agent::CascadeInfo rep;
                auto st = stub->StartCascade(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return jsonResponse(http::status::ok,
                                    json{{"id", rep.id()},
                                         {"remoteConferenceAddress", rep.remoteconferenceaddress()},
                                         {"remoteStreamId", rep.remotestreamid()},
                                         {"localStreamId", rep.localstreamid()},
                                         {"status", rep.status()}}, ver);
            }
            if (parts.size() == 5 && method == http::verb::delete_) {
                grpc::ClientContext ctx;
                owt::IdRequest greq;
                greq.set_id(parts[4]);
                owt::SimpleReply rep;
                auto st = stub->StopCascade(&ctx, greq, &rep);
                if (!st.ok()) {
                    return jsonResponse(http::status::internal_server_error,
                                        json{{"error", st.error_message()}}, ver);
                }
                return textResponse(http::status::ok, "Cascade stopped", ver);
            }
        }
    }

    return jsonResponse(http::status::not_found, json{{"error", "not found"}}, ver);
}

} // namespace owt_mgmt

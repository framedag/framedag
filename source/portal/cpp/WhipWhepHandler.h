// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_PORTAL_WHIP_WHEP_HANDLER_H_
#define OWT_PORTAL_WHIP_WHEP_HANDLER_H_

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <boost/beast/http.hpp>

namespace owt_portal {

class PortalServer;

class WhipWhepHandler {
public:
    using HttpRequest = boost::beast::http::request<boost::beast::http::string_body>;
    using HttpResponse = boost::beast::http::response<boost::beast::http::string_body>;

    explicit WhipWhepHandler(PortalServer* server);
    ~WhipWhepHandler() = default;

    static bool isWhipWhepTarget(std::string_view target);
    static HttpResponse optionsResponse(unsigned version);

    // Blocking call (performs gRPC + waits for SDP Answer); run on worker thread, not io_context.
    [[nodiscard]] HttpResponse handleRequest(const HttpRequest& req);

private:
    struct WhipWhepResource {
        std::string resourceId;
        bool isWhip = true;
        std::string participantId;
        std::string sessionId;
        std::string transportId;
        std::string roomId;
        std::string confEndpoint;
        std::string etag;
    };

    HttpResponse handlePostWhip(const HttpRequest& req, const std::string& pathRoom, const std::string& query);
    HttpResponse handlePostWhep(const HttpRequest& req, const std::string& pathRoom, const std::string& query);
    HttpResponse handlePatchResource(const HttpRequest& req, bool isWhip, const std::string& resourceId);
    HttpResponse handleDeleteResource(const HttpRequest& req, bool isWhip, const std::string& resourceId);

    static void applyCorsHeaders(HttpResponse& res);
    static HttpResponse makeError(boost::beast::http::status status,
                                  const std::string& message,
                                  unsigned version);

    PortalServer* m_server;
    std::atomic<uint64_t> m_idCounter{1};
    std::mutex m_mutex;
    std::unordered_map<std::string, WhipWhepResource> m_resources;
};

} // namespace owt_portal

#endif // OWT_PORTAL_WHIP_WHEP_HANDLER_H_

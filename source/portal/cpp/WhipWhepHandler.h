// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_PORTAL_WHIP_WHEP_HANDLER_H_
#define FRAMEDAG_PORTAL_WHIP_WHEP_HANDLER_H_

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include "NetHttp.h"


namespace framedag_portal {

class PortalServer;

class WhipWhepHandler {
public:
    using HttpRequest = framedag_net::http::HttpRequest;
    using HttpResponse = framedag_net::http::HttpResponse;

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
        std::string endpointId;
        std::string mediaTargetId;
        std::string transportId;
        std::string sessionId;
        std::string mediaHubEndpoint;
        std::string etag;
    };

    HttpResponse handlePostWhip(const HttpRequest& req, const std::string& pathMediaSession, const std::string& query);
    HttpResponse handlePostWhep(const HttpRequest& req, const std::string& pathMediaSession, const std::string& query);
    HttpResponse handlePatchResource(const HttpRequest& req, bool isWhip, const std::string& resourceId);
    HttpResponse handleDeleteResource(const HttpRequest& req, bool isWhip, const std::string& resourceId);

    static void applyCorsHeaders(HttpResponse& res);
    static HttpResponse makeError(framedag_net::http::Status status,
                                  const std::string& message,
                                  unsigned version);

    PortalServer* m_server;
    std::atomic<uint64_t> m_idCounter{1};
    std::mutex m_mutex;
    std::unordered_map<std::string, WhipWhepResource> m_resources;
};

} // namespace framedag_portal

#endif // FRAMEDAG_PORTAL_WHIP_WHEP_HANDLER_H_

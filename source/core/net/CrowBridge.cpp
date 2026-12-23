// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "CrowBridge.h"

namespace owt_net::crow_bridge {

namespace {

http::Verb toVerb(crow::HTTPMethod method) noexcept
{
    switch (method) {
        case crow::HTTPMethod::Get: return http::Verb::get;
        case crow::HTTPMethod::Post: return http::Verb::post;
        case crow::HTTPMethod::Put: return http::Verb::put;
        case crow::HTTPMethod::Patch: return http::Verb::patch;
        case crow::HTTPMethod::Delete: return http::Verb::delete_;
        case crow::HTTPMethod::Head: return http::Verb::head;
        case crow::HTTPMethod::Options: return http::Verb::options;
        default: return http::Verb::unknown;
    }
}

} // namespace

http::HttpRequest fromCrow(const crow::request& request)
{
    http::Headers headers;
    for (const auto& [name, value] : request.headers) {
        headers.add(name, value);
    }
    const unsigned version =
        static_cast<unsigned>(request.http_ver_major) * 10u +
        static_cast<unsigned>(request.http_ver_minor);
    return http::HttpRequest{
        toVerb(request.method),
        std::string(request.raw_url),
        version == 0 ? 11u : version,
        std::move(headers),
        request.body,
    };
}

void toCrow(const http::HttpResponse& response, crow::response& out)
{
    out.code = static_cast<int>(response.status());
    out.body = response.body();
    out.headers.clear();
    for (const auto& [name, value] : response.headers().entries()) {
        out.add_header(name, value);
    }
}

} // namespace owt_net::crow_bridge

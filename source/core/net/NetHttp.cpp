// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "NetHttp.h"

#include <algorithm>
#include <cctype>
#include <ranges>

namespace framedag_net::http {

namespace {

bool headerNameEquals(std::string_view a, std::string_view b) noexcept
{
    return a.size() == b.size() &&
           std::ranges::equal(a, b, [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

} // namespace

bool Headers::equalsIgnoreCase(std::string_view a, std::string_view b) noexcept
{
    return headerNameEquals(a, b);
}

std::string_view Headers::nameOf(Field name) noexcept
{
    switch (name) {
        case Field::authorization: return "Authorization";
        case Field::content_type: return "Content-Type";
        case Field::cookie: return "Cookie";
        case Field::origin: return "Origin";
        case Field::vary: return "Vary";
        case Field::access_control_allow_credentials:
            return "Access-Control-Allow-Credentials";
        case Field::access_control_allow_headers: return "Access-Control-Allow-Headers";
        case Field::access_control_allow_methods: return "Access-Control-Allow-Methods";
        case Field::access_control_allow_origin: return "Access-Control-Allow-Origin";
        case Field::access_control_expose_headers: return "Access-Control-Expose-Headers";
        case Field::set_cookie: return "Set-Cookie";
        case Field::etag: return "ETag";
        case Field::location: return "Location";
        case Field::www_authenticate: return "WWW-Authenticate";
        case Field::host: return "Host";
        case Field::upgrade: return "Upgrade";
        case Field::connection: return "Connection";
    }
    return {};
}

void Headers::set(Field name, std::string_view value)
{
    set(nameOf(name), value);
}

void Headers::set(std::string_view name, std::string_view value)
{
    std::erase_if(m_entries, [&](const Entry& entry) {
        return equalsIgnoreCase(entry.first, name);
    });
    m_entries.emplace_back(std::string(name), std::string(value));
}

void Headers::add(Field name, std::string_view value)
{
    add(nameOf(name), value);
}

void Headers::add(std::string_view name, std::string_view value)
{
    m_entries.emplace_back(std::string(name), std::string(value));
}

Headers::const_iterator Headers::find(Field name) const noexcept
{
    return find(nameOf(name));
}

Headers::const_iterator Headers::find(std::string_view name) const noexcept
{
    return std::ranges::find_if(m_entries, [&](const Entry& entry) {
        return equalsIgnoreCase(entry.first, name);
    });
}

std::optional<std::string_view> Headers::get(Field name) const noexcept
{
    return get(nameOf(name));
}

std::optional<std::string_view> Headers::get(std::string_view name) const noexcept
{
    const auto it = find(name);
    if (it == m_entries.end()) {
        return std::nullopt;
    }
    return std::string_view(it->second);
}

HttpRequest::HttpRequest(Verb method,
                         std::string target,
                         unsigned version,
                         Headers headers,
                         std::string body)
    : m_method(method)
    , m_target(std::move(target))
    , m_version(version)
    , m_headers(std::move(headers))
    , m_body(std::move(body))
{
}

HttpResponse::HttpResponse(Status status, unsigned version)
    : m_status(status)
    , m_version(version)
{
}

std::string_view reasonPhrase(Status status) noexcept
{
    switch (status) {
        case Status::ok: return "OK";
        case Status::created: return "Created";
        case Status::no_content: return "No Content";
        case Status::bad_request: return "Bad Request";
        case Status::unauthorized: return "Unauthorized";
        case Status::forbidden: return "Forbidden";
        case Status::not_found: return "Not Found";
        case Status::upgrade_required: return "Upgrade Required";
        case Status::internal_server_error: return "Internal Server Error";
        case Status::bad_gateway: return "Bad Gateway";
        case Status::service_unavailable: return "Service Unavailable";
        case Status::gateway_timeout: return "Gateway Timeout";
    }
    return "Unknown";
}

} // namespace framedag_net::http

// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_NET_HTTP_H_
#define FRAMEDAG_NET_HTTP_H_

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace framedag_net::http {

enum class Verb {
    get = 0,
    post,
    put,
    patch,
    delete_,
    head,
    options,
    unknown,
};
using verb = Verb;

enum class Status : unsigned {
    ok = 200,
    created = 201,
    no_content = 204,
    bad_request = 400,
    unauthorized = 401,
    forbidden = 403,
    not_found = 404,
    upgrade_required = 426,
    internal_server_error = 500,
    bad_gateway = 502,
    service_unavailable = 503,
    gateway_timeout = 504,
};
using status = Status;

enum class Field {
    authorization,
    content_type,
    cookie,
    origin,
    vary,
    access_control_allow_credentials,
    access_control_allow_headers,
    access_control_allow_methods,
    access_control_allow_origin,
    access_control_expose_headers,
    set_cookie,
    etag,
    location,
    www_authenticate,
    host,
    upgrade,
    connection,
};
using field = Field;

class Headers final {
public:
    using Entry = std::pair<std::string, std::string>;
    using const_iterator = std::vector<Entry>::const_iterator;

    void set(Field name, std::string_view value);
    void set(std::string_view name, std::string_view value);
    void add(Field name, std::string_view value);
    void add(std::string_view name, std::string_view value);

    [[nodiscard]] const_iterator find(Field name) const noexcept;
    [[nodiscard]] const_iterator find(std::string_view name) const noexcept;
    [[nodiscard]] const_iterator end() const noexcept { return m_entries.end(); }
    [[nodiscard]] std::optional<std::string_view> get(Field name) const noexcept;
    [[nodiscard]] std::optional<std::string_view> get(std::string_view name) const noexcept;
    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return m_entries; }
    [[nodiscard]] bool empty() const noexcept { return m_entries.empty(); }

    [[nodiscard]] static std::string_view nameOf(Field name) noexcept;

private:
    static bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept;

    std::vector<Entry> m_entries;
};

class HttpRequest final {
public:
    HttpRequest() = default;
    HttpRequest(Verb method,
                std::string target,
                unsigned version,
                Headers headers,
                std::string body);

    [[nodiscard]] Verb method() const noexcept { return m_method; }
    [[nodiscard]] std::string_view target() const noexcept { return m_target; }
    [[nodiscard]] unsigned version() const noexcept { return m_version; }
    [[nodiscard]] const std::string& body() const noexcept { return m_body; }
    [[nodiscard]] const Headers& headers() const noexcept { return m_headers; }

    [[nodiscard]] Headers::const_iterator find(Field name) const noexcept
    {
        return m_headers.find(name);
    }
    [[nodiscard]] Headers::const_iterator find(std::string_view name) const noexcept
    {
        return m_headers.find(name);
    }
    [[nodiscard]] Headers::const_iterator end() const noexcept { return m_headers.end(); }

private:
    Verb m_method = Verb::get;
    std::string m_target;
    unsigned m_version = 11;
    Headers m_headers;
    std::string m_body;
};

class HttpResponse final {
public:
    HttpResponse() = default;
    HttpResponse(Status status, unsigned version = 11);

    [[nodiscard]] Status status() const noexcept { return m_status; }
    [[nodiscard]] unsigned version() const noexcept { return m_version; }
    [[nodiscard]] std::string& body() noexcept { return m_body; }
    [[nodiscard]] const std::string& body() const noexcept { return m_body; }
    [[nodiscard]] Headers& headers() noexcept { return m_headers; }
    [[nodiscard]] const Headers& headers() const noexcept { return m_headers; }

    void set(Field name, std::string_view value) { m_headers.set(name, value); }
    void set(std::string_view name, std::string_view value) { m_headers.set(name, value); }
    void add(Field name, std::string_view value) { m_headers.add(name, value); }
    void add(std::string_view name, std::string_view value) { m_headers.add(name, value); }

    // Present for compatibility with previous response builders; framing is
    // handled by the HTTP server transport.
    void prepare_payload() noexcept {}

private:
    Status m_status = Status::ok;
    unsigned m_version = 11;
    Headers m_headers;
    std::string m_body;
};

[[nodiscard]] std::string_view reasonPhrase(Status status) noexcept;

} // namespace framedag_net::http

#endif // FRAMEDAG_NET_HTTP_H_

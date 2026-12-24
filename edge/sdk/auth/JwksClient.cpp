// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "JwksClient.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string_view>

#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXSocketTLSOptions.h>

namespace framedag_auth {

namespace {

std::string urlEncode(std::string_view s)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

HttpJsonResult performHttpRequest(const std::string& url,
                                  bool post,
                                  const std::string& contentType,
                                  const std::string& body,
                                  int timeoutMs,
                                  bool tlsVerify)
{
    HttpJsonResult result;
    if (url.starts_with("file://")) {
        const std::string path = url.substr(7);
        std::ifstream ifs(path);
        if (!ifs) {
            result.error = "failed to open file: " + path;
            return result;
        }
        const std::string content{std::istreambuf_iterator<char>(ifs),
                                  std::istreambuf_iterator<char>()};
        auto json = nlohmann::json::parse(content, nullptr, false);
        if (json.is_discarded()) {
            result.error = "invalid JSON in file: " + path;
            return result;
        }
        result.ok = true;
        result.statusCode = 200;
        result.body = std::move(json);
        return result;
    }

    try {
        ix::HttpClient client;
        ix::SocketTLSOptions tls;
        tls.tls = true;
        tls.caFile = tlsVerify ? "SYSTEM" : "NONE";
        client.setTLSOptions(tls);

        auto args = client.createRequest();
        args->connectTimeout = std::max(1, (timeoutMs + 999) / 1000);
        args->transferTimeout = std::max(1, (timeoutMs + 999) / 1000);
        args->compress = false;
        args->extraHeaders["Accept"] = "application/json";
        args->extraHeaders["User-Agent"] = "framedag-cpp20-auth/1.0";
        if (!contentType.empty()) {
            args->extraHeaders["Content-Type"] = contentType;
        }

        const auto response = post
                                  ? client.post(url, body, args)
                                  : client.get(url, args);
        if (!response) {
            result.error = "HTTP request failed";
            return result;
        }
        if (response->errorCode != ix::HttpErrorCode::Ok) {
            result.error = response->errorMsg.empty()
                               ? "HTTP transfer error"
                               : response->errorMsg;
            return result;
        }

        result.statusCode = response->statusCode;
        auto parsedJson = nlohmann::json::parse(response->body, nullptr, false);
        if (parsedJson.is_discarded()) {
            result.error = "non-JSON response (HTTP " + std::to_string(result.statusCode) + ")";
            return result;
        }
        result.body = std::move(parsedJson);
        result.ok = (result.statusCode >= 200 && result.statusCode < 300);
        if (!result.ok) {
            result.error = result.body.value(
                "error_description",
                result.body.value("error", "HTTP " + std::to_string(result.statusCode)));
        }
        return result;
    } catch (const std::exception& ex) {
        result.error = ex.what();
        return result;
    }
}

std::string stripTrailingSlash(std::string s)
{
    while (!s.empty() && s.back() == '/') {
        s.pop_back();
    }
    return s;
}

} // namespace

HttpJsonResult httpGetJson(const std::string& url, int timeoutMs, bool tlsVerify)
{
    return performHttpRequest(url, false, "", "", timeoutMs, tlsVerify);
}

HttpJsonResult httpPostFormJson(
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& formFields,
    int timeoutMs,
    bool tlsVerify)
{
    std::string body;
    for (size_t i = 0; i < formFields.size(); ++i) {
        if (i > 0) body.push_back('&');
        body += urlEncode(formFields[i].first) + "=" + urlEncode(formFields[i].second);
    }
    return performHttpRequest(
        url, true, "application/x-www-form-urlencoded", body, timeoutMs, tlsVerify);
}

std::optional<OidcDiscoveryDoc> fetchOidcDiscovery(const std::string& issuer,
                                                   int timeoutMs,
                                                   bool tlsVerify,
                                                   std::string* errorOut)
{
    if (issuer.empty()) {
        if (errorOut) *errorOut = "empty OIDC issuer";
        return std::nullopt;
    }
    const std::string url = stripTrailingSlash(issuer) + "/.well-known/openid-configuration";
    auto res = httpGetJson(url, timeoutMs, tlsVerify);
    if (!res.ok || !res.body.is_object()) {
        if (errorOut) *errorOut = res.error.empty() ? "OIDC discovery failed" : res.error;
        return std::nullopt;
    }
    OidcDiscoveryDoc doc;
    doc.issuer = res.body.value("issuer", issuer);
    doc.jwksUri = res.body.value("jwks_uri", "");
    doc.authorizationEndpoint = res.body.value("authorization_endpoint", "");
    doc.tokenEndpoint = res.body.value("token_endpoint", "");
    doc.userinfoEndpoint = res.body.value("userinfo_endpoint", "");
    if (doc.jwksUri.empty()) {
        if (errorOut) *errorOut = "OIDC discovery missing jwks_uri";
        return std::nullopt;
    }
    return doc;
}

JwksClient::JwksClient(Options opts)
    : m_opts(std::move(opts))
{
    if (!m_opts.staticJwksJson.empty()) {
        auto parsed = nlohmann::json::parse(m_opts.staticJwksJson, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object() && parsed.contains("keys")) {
            m_cachedJwks = std::move(parsed);
            m_hasFetched = true;
            m_lastFetch = std::chrono::steady_clock::now();
        }
    }
}

std::optional<OidcDiscoveryDoc> JwksClient::discovery(std::string& errorOut)
{
    std::scoped_lock lock(m_mutex);
    if (m_discovery) {
        return m_discovery;
    }
    if (m_opts.oidcIssuer.empty()) {
        errorOut = "OIDC issuer not configured";
        return std::nullopt;
    }
    auto doc = fetchOidcDiscovery(m_opts.oidcIssuer, m_opts.httpTimeoutMs, m_opts.tlsVerify, &errorOut);
    if (doc) {
        m_discovery = *doc;
        if (m_opts.jwksUri.empty()) {
            m_opts.jwksUri = doc->jwksUri;
        }
    }
    return doc;
}

bool JwksClient::refresh(bool force, std::string& errorOut)
{
    std::scoped_lock lock(m_mutex);
    if (!m_opts.staticJwksJson.empty() && m_cachedJwks) {
        return true;
    }
    const auto now = std::chrono::steady_clock::now();
    if (m_hasFetched) {
        const auto age = std::chrono::duration_cast<std::chrono::seconds>(now - m_lastFetch).count();
        if (!force && age < m_opts.cacheTtlSec) {
            return m_cachedJwks.has_value();
        }
        if (force && age < m_opts.refreshCooldownSec && m_cachedJwks.has_value()) {
            return true;
        }
    }

    std::string uri = m_opts.jwksUri;
    if (uri.empty() && !m_opts.oidcIssuer.empty()) {
        auto doc = fetchOidcDiscovery(
            m_opts.oidcIssuer, m_opts.httpTimeoutMs, m_opts.tlsVerify, &errorOut);
        if (!doc) {
            return false;
        }
        m_discovery = *doc;
        m_opts.jwksUri = doc->jwksUri;
        uri = doc->jwksUri;
    }
    if (uri.empty()) {
        errorOut = "JWKS URI not configured";
        return false;
    }

    auto res = httpGetJson(uri, m_opts.httpTimeoutMs, m_opts.tlsVerify);
    if (!res.ok || !res.body.is_object() || !res.body.contains("keys") || !res.body["keys"].is_array()) {
        errorOut = res.error.empty() ? "invalid JWKS response" : res.error;
        return false;
    }
    m_cachedJwks = std::move(res.body);
    m_lastFetch = now;
    m_hasFetched = true;
    return true;
}

std::optional<nlohmann::json> JwksClient::getJwks(std::string& errorOut)
{
    {
        std::scoped_lock lock(m_mutex);
        if (m_cachedJwks) {
            if (!m_opts.staticJwksJson.empty()) {
                return m_cachedJwks;
            }
            const auto age = std::chrono::duration_cast<std::chrono::seconds>(
                                 std::chrono::steady_clock::now() - m_lastFetch)
                                 .count();
            if (age < m_opts.cacheTtlSec) {
                return m_cachedJwks;
            }
        }
    }
    if (!refresh(false, errorOut)) {
        std::scoped_lock lock(m_mutex);
        return m_cachedJwks;
    }
    std::scoped_lock lock(m_mutex);
    return m_cachedJwks;
}

bool JwksClient::verifyJwt(std::string_view token,
                           const JwtVerifyOptions& opts,
                           nlohmann::json& payloadOut,
                           std::string& errorOut)
{
    auto jwks = getJwks(errorOut);
    if (!jwks) {
        if (errorOut.empty()) errorOut = "JWKS unavailable";
        return false;
    }
    if (verifyJwtWithJwks(token, *jwks, opts, payloadOut, errorOut)) {
        return true;
    }
    // Retry once after refreshing JWKS in case of key rotation (unknown kid).
    if (m_opts.staticJwksJson.empty()) {
        std::string refreshErr;
        if (refresh(true, refreshErr)) {
            std::scoped_lock lock(m_mutex);
            if (m_cachedJwks) {
                return verifyJwtWithJwks(token, *m_cachedJwks, opts, payloadOut, errorOut);
            }
        }
    }
    return false;
}

} // namespace framedag_auth

// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <openssl/bn.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <Crypto.h>
#include <Jwt.h>
#include "ManagementApiServer.h"

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;
using json = nlohmann::json;

int64_t nowSec()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

http::response<http::string_body> doHttp(
    uint16_t port,
    http::verb method,
    const std::string& target,
    const std::string& body = "",
    const std::string& authHeader = "",
    const std::string& cookieHeader = "")
{
    boost::asio::io_context ioc;
    tcp::socket socket(ioc);
    socket.connect(tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));

    http::request<http::string_body> req{method, target, 11};
    req.set(http::field::host, "127.0.0.1:" + std::to_string(port));
    req.set(http::field::content_type, "application/json");
    if (!authHeader.empty()) req.set(http::field::authorization, authHeader);
    if (!cookieHeader.empty()) req.set(http::field::cookie, cookieHeader);
    if (!body.empty()) {
        req.body() = body;
        req.prepare_payload();
    }

    http::write(socket, req);
    beast::flat_buffer buf;
    http::response<http::string_body> res;
    http::read(socket, buf, res);
    beast::error_code ec;
    socket.shutdown(tcp::socket::shutdown_both, ec);
    return res;
}

std::string extractCookiePair(const http::response<http::string_body>& res, const std::string& name)
{
    auto it = res.find(http::field::set_cookie);
    if (it == res.end()) return "";
    std::string hdr(it->value());
    const size_t semi = hdr.find(';');
    const std::string pair = semi == std::string::npos ? hdr : hdr.substr(0, semi);
    if (pair.starts_with(name + "=")) return pair;
    return "";
}

struct TestAsymmetricKey {
    EVP_PKEY* pkey = nullptr;
    std::string publicPem;
    json jwk;

    ~TestAsymmetricKey()
    {
        if (pkey) EVP_PKEY_free(pkey);
    }

    static std::unique_ptr<TestAsymmetricKey> generateRsa(const std::string& kid)
    {
        auto out = std::make_unique<TestAsymmetricKey>();
        EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
        EXPECT_NE(ctx, nullptr);
        EXPECT_GT(EVP_PKEY_keygen_init(ctx), 0);
        EXPECT_GT(EVP_PKEY_CTX_set_rsa_keygen_bits(ctx, 2048), 0);
        EXPECT_GT(EVP_PKEY_keygen(ctx, &out->pkey), 0);
        EVP_PKEY_CTX_free(ctx);

        BIO* bio = BIO_new(BIO_s_mem());
        PEM_write_bio_PUBKEY(bio, out->pkey);
        BUF_MEM* mem = nullptr;
        BIO_get_mem_ptr(bio, &mem);
        out->publicPem.assign(mem->data, mem->length);
        BIO_free(bio);

        auto j = owt_auth::publicJwkFromPem(out->publicPem, kid, "RS256");
        EXPECT_TRUE(j.has_value());
        out->jwk = *j;
        return out;
    }

    static std::unique_ptr<TestAsymmetricKey> generateEcP256(const std::string& kid)
    {
        auto out = std::make_unique<TestAsymmetricKey>();
        EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, nullptr);
        EXPECT_NE(ctx, nullptr);
        EXPECT_GT(EVP_PKEY_keygen_init(ctx), 0);
        EXPECT_GT(EVP_PKEY_CTX_set_ec_paramgen_curve_nid(ctx, NID_X9_62_prime256v1), 0);
        EXPECT_GT(EVP_PKEY_keygen(ctx, &out->pkey), 0);
        EVP_PKEY_CTX_free(ctx);

        BIO* bio = BIO_new(BIO_s_mem());
        PEM_write_bio_PUBKEY(bio, out->pkey);
        BUF_MEM* mem = nullptr;
        BIO_get_mem_ptr(bio, &mem);
        out->publicPem.assign(mem->data, mem->length);
        BIO_free(bio);

        auto j = owt_auth::publicJwkFromPem(out->publicPem, kid, "ES256");
        EXPECT_TRUE(j.has_value());
        out->jwk = *j;
        return out;
    }

    std::string signRs256(const json& payload, const std::string& kid) const
    {
        json header = {{"alg", "RS256"}, {"typ", "JWT"}, {"kid", kid}};
        std::string input = owt_auth::base64UrlEncode(header.dump()) + "." +
                            owt_auth::base64UrlEncode(payload.dump());
        EVP_MD_CTX* md = EVP_MD_CTX_new();
        size_t len = 0;
        EVP_DigestSignInit(md, nullptr, EVP_sha256(), nullptr, pkey);
        EVP_DigestSignUpdate(md, input.data(), input.size());
        EVP_DigestSignFinal(md, nullptr, &len);
        std::vector<uint8_t> sig(len);
        EVP_DigestSignFinal(md, sig.data(), &len);
        sig.resize(len);
        EVP_MD_CTX_free(md);
        return input + "." + owt_auth::base64UrlEncode(sig);
    }

    std::string signEs256(const json& payload, const std::string& kid) const
    {
        json header = {{"alg", "ES256"}, {"typ", "JWT"}, {"kid", kid}};
        std::string input = owt_auth::base64UrlEncode(header.dump()) + "." +
                            owt_auth::base64UrlEncode(payload.dump());
        EVP_MD_CTX* md = EVP_MD_CTX_new();
        size_t len = 0;
        EVP_DigestSignInit(md, nullptr, EVP_sha256(), nullptr, pkey);
        EVP_DigestSignUpdate(md, input.data(), input.size());
        EVP_DigestSignFinal(md, nullptr, &len);
        std::vector<uint8_t> der(len);
        EVP_DigestSignFinal(md, der.data(), &len);
        der.resize(len);
        EVP_MD_CTX_free(md);

        const unsigned char* p = der.data();
        ECDSA_SIG* esig = d2i_ECDSA_SIG(nullptr, &p, static_cast<long>(der.size()));
        const BIGNUM* r = nullptr;
        const BIGNUM* s = nullptr;
        ECDSA_SIG_get0(esig, &r, &s);
        std::vector<uint8_t> raw(64, 0);
        BN_bn2binpad(r, raw.data(), 32);
        BN_bn2binpad(s, raw.data() + 32, 32);
        ECDSA_SIG_free(esig);
        return input + "." + owt_auth::base64UrlEncode(raw);
    }
};

class MockOidcServer {
public:
    MockOidcServer(json jwks, std::string idTokenToIssue)
        : m_jwks(std::move(jwks))
        , m_idToken(std::move(idTokenToIssue))
    {
        tcp::endpoint ep(boost::asio::ip::make_address("127.0.0.1"), 0);
        m_acceptor = std::make_unique<tcp::acceptor>(m_ioc, ep);
        m_port = m_acceptor->local_endpoint().port();
        m_issuer = "http://127.0.0.1:" + std::to_string(m_port);
        doAccept();
        m_thread = std::jthread([this] { m_ioc.run(); });
    }

    ~MockOidcServer()
    {
        m_running.store(false);
        boost::system::error_code ec;
        if (m_acceptor) m_acceptor->close(ec);
        m_ioc.stop();
        if (m_thread.joinable()) m_thread.join();
    }

    uint16_t port() const { return m_port; }
    const std::string& issuer() const { return m_issuer; }
    void setIdToken(std::string tok) { m_idToken = std::move(tok); }

private:
    void doAccept()
    {
        if (!m_running.load()) return;
        m_acceptor->async_accept([this](boost::system::error_code ec, tcp::socket sock) {
            if (!ec) {
                auto buf = std::make_shared<beast::flat_buffer>();
                auto req = std::make_shared<http::request<http::string_body>>();
                auto sp = std::make_shared<tcp::socket>(std::move(sock));
                http::read(*sp, *buf, *req, ec);
                if (!ec) {
                    http::response<http::string_body> res{http::status::ok, req->version()};
                    res.set(http::field::content_type, "application/json");
                    const std::string target(req->target());
                    if (target == "/.well-known/openid-configuration") {
                        res.body() = json{
                            {"issuer", m_issuer},
                            {"jwks_uri", m_issuer + "/jwks"},
                            {"authorization_endpoint", m_issuer + "/authorize"},
                            {"token_endpoint", m_issuer + "/token"},
                        }.dump();
                    } else if (target == "/jwks") {
                        res.body() = m_jwks.dump();
                    } else if (target == "/token" && req->method() == http::verb::post) {
                        res.body() = json{{"id_token", m_idToken}, {"token_type", "Bearer"}}.dump();
                    } else {
                        res.result(http::status::not_found);
                        res.body() = R"({"error":"not_found"})";
                    }
                    res.prepare_payload();
                    http::write(*sp, res, ec);
                }
                sp->shutdown(tcp::socket::shutdown_both, ec);
            }
            if (m_running.load()) doAccept();
        });
    }

    json m_jwks;
    std::string m_idToken;
    boost::asio::io_context m_ioc;
    std::unique_ptr<tcp::acceptor> m_acceptor;
    std::jthread m_thread;
    std::atomic<bool> m_running{true};
    uint16_t m_port = 0;
    std::string m_issuer;
};

} // namespace

TEST(AuthCryptoAndJwtTest, ScryptApiKeyAndEdDsaRs256Es256Hs256)
{
    const std::string hash = owt_auth::hashPasswordScrypt("S3curePass!");
    EXPECT_TRUE(owt_auth::verifyPasswordScrypt("S3curePass!", hash));
    EXPECT_FALSE(owt_auth::verifyPasswordScrypt("WrongPass!", hash));

    auto apiKey = owt_auth::generateApiKey();
    EXPECT_TRUE(owt_auth::isApiKeyFormat(apiKey.fullKey));
    auto parsed = owt_auth::parseApiKey(apiKey.fullKey);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->id, apiKey.id);
    EXPECT_EQ(owt_auth::sha256Hex(parsed->secret), apiKey.secretHash);

    const int64_t now = nowSec();
    json claims = {{"iss", "test-iss"}, {"aud", "owt"}, {"sub", "u1"}, {"iat", now}, {"exp", now + 60}};

    // EdDSA
    auto ed = owt_auth::Ed25519KeyPair::generate("ed-1");
    const std::string edJwt = owt_auth::signJwtEd25519(claims, ed);
    owt_auth::JwtVerifyOptions opts;
    opts.expectedIssuer = "test-iss";
    opts.expectedAudience = "owt";
    json out;
    std::string err;
    EXPECT_TRUE(owt_auth::verifyJwtWithJwk(edJwt, ed.toPublicJwk(), opts, out, err)) << err;
    EXPECT_EQ(out["sub"], "u1");
    EXPECT_FALSE(owt_auth::verifyJwtWithJwk(edJwt + "x", ed.toPublicJwk(), opts, out, err));

    // RS256
    auto rsa = TestAsymmetricKey::generateRsa("rsa-1");
    const std::string rsJwt = rsa->signRs256(claims, "rsa-1");
    EXPECT_TRUE(owt_auth::verifyJwtWithJwk(rsJwt, rsa->jwk, opts, out, err)) << err;

    // ES256
    auto ec = TestAsymmetricKey::generateEcP256("ec-1");
    const std::string esJwt = ec->signEs256(claims, "ec-1");
    EXPECT_TRUE(owt_auth::verifyJwtWithJwk(esJwt, ec->jwk, opts, out, err)) << err;

    // HS256
    const std::string hsJwt = owt_auth::signJwtHs256(claims, "shared-secret");
    EXPECT_TRUE(owt_auth::verifyJwtHs256(hsJwt, "shared-secret", opts, out, err)) << err;
    EXPECT_FALSE(owt_auth::verifyJwtHs256(hsJwt, "wrong-secret", opts, out, err));

    // Expired claim rejected
    json expiredClaims = claims;
    expiredClaims["exp"] = now - 120;
    const std::string expJwt = owt_auth::signJwtEd25519(expiredClaims, ed);
    EXPECT_FALSE(owt_auth::verifyJwtWithJwk(expJwt, ed.toPublicJwk(), opts, out, err));
}

TEST(AuthApiAndOidcTest, AdminSessionApiKeyScopesAndOidcJwksFlow)
{
    auto rsa = TestAsymmetricKey::generateRsa("oidc-rsa-1");
    auto ec = TestAsymmetricKey::generateEcP256("oidc-ec-1");
    json oidcJwks = {{"keys", json::array({rsa->jwk, ec->jwk})}};

    MockOidcServer oidcServer(oidcJwks, "");
    const std::string iss = oidcServer.issuer();

    const int64_t now = nowSec();
    const std::string adminIdToken = rsa->signRs256(
        json{{"iss", iss},
             {"aud", "owt-console"},
             {"sub", "idp-user-1"},
             {"email", "alice@example.com"},
             {"preferred_username", "alice"},
             {"roles", json::array({"owt-admin"})},
             {"iat", now},
             {"exp", now + 300}},
        "oidc-rsa-1");

    const std::string operatorEs256Token = ec->signEs256(
        json{{"iss", iss},
             {"aud", "owt-console"},
             {"sub", "idp-user-2"},
             {"email", "bob@example.com"},
             {"roles", json::array({"viewer"})},
             {"iat", now},
             {"exp", now + 300}},
        "oidc-ec-1");

    oidcServer.setIdToken(adminIdToken);

    owt_mgmt::ManagementApiConfig cfg;
    cfg.httpIp = "127.0.0.1";
    cfg.httpPort = 0;
    cfg.dbPath = ":memory:";
    cfg.bootstrapAdminUser = "admin";
    cfg.bootstrapAdminPassword = "AdminPassword!23";
    cfg.internalToken = "internal-secret-token";
    cfg.oidc.enabled = true;
    cfg.oidc.issuer = oidcServer.issuer();
    cfg.oidc.clientId = "owt-console";
    cfg.oidc.roleClaim = "roles";
    cfg.oidc.adminRoleValue = "owt-admin";
    cfg.oidc.defaultScopes = {"rooms:read"};
    cfg.oidc.allowedEmails = {"alice@example.com", "bob@example.com"};

    owt_mgmt::ManagementApiServer server(cfg);
    ASSERT_TRUE(server.start());
    const uint16_t port = server.listeningPort();

    // 1. Public JWKS & Auth config (OIDC discovered)
    auto jwksRes = doHttp(port, http::verb::get, "/.well-known/jwks.json");
    ASSERT_EQ(jwksRes.result(), http::status::ok);
    auto jwksJson = json::parse(jwksRes.body());
    ASSERT_EQ(jwksJson["keys"].size(), 1u);

    auto authCfgRes = doHttp(port, http::verb::get, "/v1/auth/config");
    ASSERT_EQ(authCfgRes.result(), http::status::ok);
    auto authCfg = json::parse(authCfgRes.body());
    EXPECT_TRUE(authCfg["oidc"]["enabled"].get<bool>());
    EXPECT_EQ(authCfg["oidc"]["authorizationEndpoint"], oidcServer.issuer() + "/authorize");

    // 2. Admin password login + refresh cookie rotation + logout
    auto badLogin = doHttp(port, http::verb::post, "/v1/auth/login",
                           R"({"username":"admin","password":"wrong"})");
    EXPECT_EQ(badLogin.result(), http::status::unauthorized);

    auto loginRes = doHttp(port, http::verb::post, "/v1/auth/login",
                           R"({"username":"admin","password":"AdminPassword!23"})");
    ASSERT_EQ(loginRes.result(), http::status::ok) << loginRes.body();
    const std::string access1 = json::parse(loginRes.body())["accessToken"].get<std::string>();
    const std::string cookie1 = extractCookiePair(loginRes, "owt_refresh");
    ASSERT_FALSE(cookie1.empty());

    auto meRes = doHttp(port, http::verb::get, "/v1/auth/me", "", "Bearer " + access1);
    ASSERT_EQ(meRes.result(), http::status::ok);
    EXPECT_EQ(json::parse(meRes.body())["name"], "admin");

    auto refRes = doHttp(port, http::verb::post, "/v1/auth/refresh", "", "", cookie1);
    ASSERT_EQ(refRes.result(), http::status::ok);
    const std::string cookie2 = extractCookiePair(refRes, "owt_refresh");
    ASSERT_FALSE(cookie2.empty());
    EXPECT_NE(cookie1, cookie2);
    // Old rotated refresh token must fail
    auto refReuse = doHttp(port, http::verb::post, "/v1/auth/refresh", "", "", cookie1);
    EXPECT_EQ(refReuse.result(), http::status::unauthorized);

    // 3. Create read-only scoped API key -> enforces 403 on write & keys:manage, then revoke -> 401
    auto keyRes = doHttp(
        port, http::verb::post, "/v1/api-keys",
        R"({"name":"readonly-key","scopes":["rooms:read"]})",
        "Bearer " + access1);
    ASSERT_EQ(keyRes.result(), http::status::ok) << keyRes.body();
    auto keyJson = json::parse(keyRes.body());
    const std::string roKeyId = keyJson["id"].get<std::string>();
    const std::string roFullKey = keyJson["key"].get<std::string>();
    EXPECT_TRUE(roFullKey.starts_with("owt_sk_"));

    EXPECT_EQ(doHttp(port, http::verb::get, "/v1/rooms", "", "Bearer " + roFullKey).result(),
              http::status::ok);
    EXPECT_EQ(doHttp(port, http::verb::post, "/v1/rooms", R"({"name":"denied"})",
                     "Bearer " + roFullKey).result(),
              http::status::forbidden);
    EXPECT_EQ(doHttp(port, http::verb::get, "/v1/api-keys", "", "Bearer " + roFullKey).result(),
              http::status::forbidden);

    ASSERT_EQ(doHttp(port, http::verb::post, "/v1/api-keys/" + roKeyId + "/revoke", "",
                     "Bearer " + access1).result(),
              http::status::ok);
    EXPECT_EQ(doHttp(port, http::verb::get, "/v1/rooms", "", "Bearer " + roFullKey).result(),
              http::status::unauthorized);

    // 4. OIDC Auth Code exchange (RS256 ID token -> admin scopes)
    auto oidcEx = doHttp(
        port, http::verb::post, "/v1/auth/oidc/exchange",
        json{{"code", "mock-code"}, {"codeVerifier", "mock-verifier"}, {"redirectUri", "http://127.0.0.1:5173/"}}.dump());
    ASSERT_EQ(oidcEx.result(), http::status::ok) << oidcEx.body();
    auto oidcBody = json::parse(oidcEx.body());
    EXPECT_EQ(oidcBody["user"]["role"], "admin");
    EXPECT_EQ(oidcBody["user"]["kind"], "oidc_user");
    const std::string oidcAccess = oidcBody["accessToken"].get<std::string>();
    EXPECT_EQ(doHttp(port, http::verb::get, "/v1/api-keys", "", "Bearer " + oidcAccess).result(),
              http::status::ok);

    // 5. Direct OIDC Bearer JWT (ES256 -> operator rooms:read only)
    EXPECT_EQ(doHttp(port, http::verb::get, "/v1/rooms", "", "Bearer " + operatorEs256Token).result(),
              http::status::ok);
    EXPECT_EQ(doHttp(port, http::verb::post, "/v1/rooms", R"({"name":"nope"})",
                     "Bearer " + operatorEs256Token).result(),
              http::status::forbidden);

    // 6. Disallowed email rejected with 403
    const std::string badEmailTok = rsa->signRs256(
        json{{"iss", iss},
             {"aud", "owt-console"},
             {"sub", "evil"},
             {"email", "eve@evil.com"},
             {"iat", now},
             {"exp", now + 300}},
        "oidc-rsa-1");
    EXPECT_EQ(doHttp(port, http::verb::post, "/v1/auth/oidc/exchange",
                     json{{"idToken", badEmailTok}}.dump()).result(),
              http::status::forbidden);

    // 7. Internal token consume requires internal Bearer token & prevents replay
    auto roomRes = doHttp(port, http::verb::post, "/v1/rooms", R"({"name":"jwt-room"})",
                          "Bearer " + access1);
    ASSERT_EQ(roomRes.result(), http::status::ok);
    const std::string roomId = json::parse(roomRes.body())["_id"].get<std::string>();
    auto tokRes = doHttp(port, http::verb::post, "/v1/rooms/" + roomId + "/tokens",
                         R"({"user":"alice","role":"presenter"})", "Bearer " + access1);
    ASSERT_EQ(tokRes.result(), http::status::ok);
    const std::string roomJwt = tokRes.body();

    // Anonymous call must be rejected!
    EXPECT_EQ(doHttp(port, http::verb::post, "/internal/tokens/consume",
                     json{{"token", roomJwt}}.dump()).result(),
              http::status::unauthorized);
    // Authenticated internal call succeeds once and rejects replay
    EXPECT_EQ(doHttp(port, http::verb::post, "/internal/tokens/consume",
                     json{{"token", roomJwt}}.dump(), "Bearer internal-secret-token").result(),
              http::status::ok);
    EXPECT_EQ(doHttp(port, http::verb::post, "/internal/tokens/consume",
                     json{{"token", roomJwt}}.dump(), "Bearer internal-secret-token").result(),
              http::status::unauthorized);

    // 8. Audit logs captured actions
    auto auditRes = doHttp(port, http::verb::get, "/v1/audit-logs", "", "Bearer " + access1);
    ASSERT_EQ(auditRes.result(), http::status::ok);
    EXPECT_GE(json::parse(auditRes.body()).size(), 4u);

    // 9. Logout revokes cookie2
    EXPECT_EQ(doHttp(port, http::verb::post, "/v1/auth/logout", "", "", cookie2).result(),
              http::status::ok);
    EXPECT_EQ(doHttp(port, http::verb::post, "/v1/auth/refresh", "", "", cookie2).result(),
              http::status::unauthorized);

    server.stop();
}

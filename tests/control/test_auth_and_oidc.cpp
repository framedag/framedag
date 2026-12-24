// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <crow.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <openssl/bn.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <Crypto.h>
#include <Jwt.h>
#include "ManagementApiServer.h"
#include "../support/TestNet.h"

namespace {

using json = nlohmann::json;

int64_t nowSec()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

framedag_test::HttpResponseData doHttp(
    uint16_t port,
    std::string_view method,
    const std::string& target,
    const std::string& body = "",
    const std::string& authHeader = "",
    const std::string& cookieHeader = "")
{
    std::vector<std::pair<std::string, std::string>> headers;
    headers.emplace_back("Content-Type", "application/json");
    if (!authHeader.empty()) {
        headers.emplace_back("Authorization", authHeader);
    }
    if (!cookieHeader.empty()) {
        headers.emplace_back("Cookie", cookieHeader);
    }
    return framedag_test::httpRequest(port, method, target, body, headers);
}

std::string extractCookiePair(const framedag_test::HttpResponseData& res, const std::string& name)
{
    const std::string hdr = res.header("Set-Cookie");
    if (hdr.empty()) return "";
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

        auto j = framedag_auth::publicJwkFromPem(out->publicPem, kid, "RS256");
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

        auto j = framedag_auth::publicJwkFromPem(out->publicPem, kid, "ES256");
        EXPECT_TRUE(j.has_value());
        out->jwk = *j;
        return out;
    }

    std::string signRs256(const json& payload, const std::string& kid) const
    {
        json header = {{"alg", "RS256"}, {"typ", "JWT"}, {"kid", kid}};
        std::string input = framedag_auth::base64UrlEncode(header.dump()) + "." +
                            framedag_auth::base64UrlEncode(payload.dump());
        EVP_MD_CTX* md = EVP_MD_CTX_new();
        size_t len = 0;
        EVP_DigestSignInit(md, nullptr, EVP_sha256(), nullptr, pkey);
        EVP_DigestSignUpdate(md, input.data(), input.size());
        EVP_DigestSignFinal(md, nullptr, &len);
        std::vector<uint8_t> sig(len);
        EVP_DigestSignFinal(md, sig.data(), &len);
        sig.resize(len);
        EVP_MD_CTX_free(md);
        return input + "." + framedag_auth::base64UrlEncode(sig);
    }

    std::string signEs256(const json& payload, const std::string& kid) const
    {
        json header = {{"alg", "ES256"}, {"typ", "JWT"}, {"kid", kid}};
        std::string input = framedag_auth::base64UrlEncode(header.dump()) + "." +
                            framedag_auth::base64UrlEncode(payload.dump());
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
        return input + "." + framedag_auth::base64UrlEncode(raw);
    }
};

class MockOidcServer {
public:
    MockOidcServer(json jwks, std::string idTokenToIssue)
        : m_jwks(std::move(jwks))
        , m_idToken(std::move(idTokenToIssue))
    {
        m_app.loglevel(crow::LogLevel::Warning)
            .bindaddr("127.0.0.1")
            .port(0)
            .concurrency(2)
            .signal_clear();

        auto& app = m_app;
        CROW_ROUTE(app, "/.well-known/openid-configuration").methods(crow::HTTPMethod::Get)(
            [this]() {
                crow::response res(200);
                res.set_header("Content-Type", "application/json");
                res.body = json{
                    {"issuer", m_issuer},
                    {"jwks_uri", m_issuer + "/jwks"},
                    {"authorization_endpoint", m_issuer + "/authorize"},
                    {"token_endpoint", m_issuer + "/token"},
                }.dump();
                return res;
            });
        CROW_ROUTE(app, "/jwks").methods(crow::HTTPMethod::Get)([this]() {
            crow::response res(200);
            res.set_header("Content-Type", "application/json");
            res.body = m_jwks.dump();
            return res;
        });
        CROW_ROUTE(app, "/token").methods(crow::HTTPMethod::Post)([this]() {
            crow::response res(200);
            res.set_header("Content-Type", "application/json");
            res.body = json{{"id_token", m_idToken}, {"token_type", "Bearer"}}.dump();
            return res;
        });
        CROW_CATCHALL_ROUTE(app)([](const crow::request&, crow::response& res) {
            res.code = 404;
            res.set_header("Content-Type", "application/json");
            res.body = R"({"error":"not_found"})";
            res.end();
        });

        m_future = m_app.run_async();
        if (m_app.wait_for_server_start(std::chrono::milliseconds(3000)) ==
            std::cv_status::timeout) {
            throw std::runtime_error("MockOidcServer failed to start");
        }
        m_port = m_app.port();
        m_issuer = "http://127.0.0.1:" + std::to_string(m_port);
    }

    ~MockOidcServer()
    {
        if (m_future.valid()) {
            m_app.stop();
            m_future.wait();
        }
    }

    uint16_t port() const { return m_port; }
    const std::string& issuer() const { return m_issuer; }
    void setIdToken(std::string tok) { m_idToken = std::move(tok); }

private:
    json m_jwks;
    std::string m_idToken;
    crow::SimpleApp m_app;
    std::future<void> m_future;
    std::string m_issuer;
    uint16_t m_port = 0;
};

} // namespace

TEST(AuthCryptoAndJwtTest, ScryptApiKeyAndEdDsaRs256Es256Hs256)
{
    const std::string hash = framedag_auth::hashPasswordScrypt("S3curePass!");
    EXPECT_TRUE(framedag_auth::verifyPasswordScrypt("S3curePass!", hash));
    EXPECT_FALSE(framedag_auth::verifyPasswordScrypt("WrongPass!", hash));

    auto apiKey = framedag_auth::generateApiKey();
    EXPECT_TRUE(framedag_auth::isApiKeyFormat(apiKey.fullKey));
    auto parsed = framedag_auth::parseApiKey(apiKey.fullKey);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->id, apiKey.id);
    EXPECT_EQ(framedag_auth::sha256Hex(parsed->secret), apiKey.secretHash);

    const int64_t now = nowSec();
    json claims = {{"iss", "test-iss"}, {"aud", "framedag"}, {"sub", "u1"}, {"iat", now}, {"exp", now + 60}};

    // EdDSA
    auto ed = framedag_auth::Ed25519KeyPair::generate("ed-1");
    const std::string edJwt = framedag_auth::signJwtEd25519(claims, ed);
    framedag_auth::JwtVerifyOptions opts;
    opts.expectedIssuer = "test-iss";
    opts.expectedAudience = "framedag";
    json out;
    std::string err;
    EXPECT_TRUE(framedag_auth::verifyJwtWithJwk(edJwt, ed.toPublicJwk(), opts, out, err)) << err;
    EXPECT_EQ(out["sub"], "u1");
    EXPECT_FALSE(framedag_auth::verifyJwtWithJwk(edJwt + "x", ed.toPublicJwk(), opts, out, err));

    // RS256
    auto rsa = TestAsymmetricKey::generateRsa("rsa-1");
    const std::string rsJwt = rsa->signRs256(claims, "rsa-1");
    EXPECT_TRUE(framedag_auth::verifyJwtWithJwk(rsJwt, rsa->jwk, opts, out, err)) << err;

    // ES256
    auto ec = TestAsymmetricKey::generateEcP256("ec-1");
    const std::string esJwt = ec->signEs256(claims, "ec-1");
    EXPECT_TRUE(framedag_auth::verifyJwtWithJwk(esJwt, ec->jwk, opts, out, err)) << err;

    // HS256
    const std::string hsJwt = framedag_auth::signJwtHs256(claims, "shared-secret");
    EXPECT_TRUE(framedag_auth::verifyJwtHs256(hsJwt, "shared-secret", opts, out, err)) << err;
    EXPECT_FALSE(framedag_auth::verifyJwtHs256(hsJwt, "wrong-secret", opts, out, err));

    // Expired claim rejected
    json expiredClaims = claims;
    expiredClaims["exp"] = now - 120;
    const std::string expJwt = framedag_auth::signJwtEd25519(expiredClaims, ed);
    EXPECT_FALSE(framedag_auth::verifyJwtWithJwk(expJwt, ed.toPublicJwk(), opts, out, err));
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
             {"aud", "framedag-console"},
             {"sub", "idp-user-1"},
             {"email", "alice@example.com"},
             {"preferred_username", "alice"},
             {"roles", json::array({"framedag-admin"})},
             {"iat", now},
             {"exp", now + 300}},
        "oidc-rsa-1");

    const std::string operatorEs256Token = ec->signEs256(
        json{{"iss", iss},
             {"aud", "framedag-console"},
             {"sub", "idp-user-2"},
             {"email", "bob@example.com"},
             {"roles", json::array({"viewer"})},
             {"iat", now},
             {"exp", now + 300}},
        "oidc-ec-1");

    oidcServer.setIdToken(adminIdToken);

    framedag_mgmt::ManagementApiConfig cfg;
    cfg.httpIp = "127.0.0.1";
    cfg.httpPort = 0;
    cfg.dbPath = ":memory:";
    cfg.bootstrapAdminUser = "admin";
    cfg.bootstrapAdminPassword = "AdminPassword!23";
    cfg.internalToken = "internal-secret-token";
    cfg.oidc.enabled = true;
    cfg.oidc.issuer = oidcServer.issuer();
    cfg.oidc.clientId = "framedag-console";
    cfg.oidc.roleClaim = "roles";
    cfg.oidc.adminRoleValue = "framedag-admin";
    cfg.oidc.defaultScopes = {"sessions:read"};
    cfg.oidc.allowedEmails = {"alice@example.com", "bob@example.com"};

    framedag_mgmt::ManagementApiServer server(cfg);
    ASSERT_TRUE(server.start());
    const uint16_t port = server.listeningPort();

    // 1. Public JWKS & Auth config (OIDC discovered)
    auto jwksRes = doHttp(port, "GET", "/.well-known/jwks.json");
    ASSERT_EQ(jwksRes.status, 200);
    auto jwksJson = json::parse(jwksRes.body);
    ASSERT_EQ(jwksJson["keys"].size(), 1u);

    auto authCfgRes = doHttp(port, "GET", "/v1/auth/config");
    ASSERT_EQ(authCfgRes.status, 200);
    auto authCfg = json::parse(authCfgRes.body);
    EXPECT_TRUE(authCfg["oidc"]["enabled"].get<bool>());
    EXPECT_EQ(authCfg["oidc"]["authorizationEndpoint"], oidcServer.issuer() + "/authorize");

    // 2. Admin password login + refresh cookie rotation + logout
    auto badLogin = doHttp(port, "POST", "/v1/auth/login",
                           R"({"username":"admin","password":"wrong"})");
    EXPECT_EQ(badLogin.status, 401);

    auto loginRes = doHttp(port, "POST", "/v1/auth/login",
                           R"({"username":"admin","password":"AdminPassword!23"})");
    ASSERT_EQ(loginRes.status, 200) << loginRes.body;
    const std::string access1 = json::parse(loginRes.body)["accessToken"].get<std::string>();
    const std::string cookie1 = extractCookiePair(loginRes, "framedag_refresh");
    ASSERT_FALSE(cookie1.empty());

    auto meRes = doHttp(port, "GET", "/v1/auth/me", "", "Bearer " + access1);
    ASSERT_EQ(meRes.status, 200);
    EXPECT_EQ(json::parse(meRes.body)["name"], "admin");

    auto refRes = doHttp(port, "POST", "/v1/auth/refresh", "", "", cookie1);
    ASSERT_EQ(refRes.status, 200);
    const std::string cookie2 = extractCookiePair(refRes, "framedag_refresh");
    ASSERT_FALSE(cookie2.empty());
    EXPECT_NE(cookie1, cookie2);
    // Old rotated refresh token must fail
    auto refReuse = doHttp(port, "POST", "/v1/auth/refresh", "", "", cookie1);
    EXPECT_EQ(refReuse.status, 401);

    // 3. Create read-only scoped API key -> enforces 403 on write & keys:manage, then revoke -> 401
    auto keyRes = doHttp(
        port, "POST", "/v1/api-keys",
        R"({"name":"readonly-key","scopes":["sessions:read"]})",
        "Bearer " + access1);
    ASSERT_EQ(keyRes.status, 200) << keyRes.body;
    auto keyJson = json::parse(keyRes.body);
    const std::string roKeyId = keyJson["id"].get<std::string>();
    const std::string roFullKey = keyJson["key"].get<std::string>();
    EXPECT_TRUE(roFullKey.starts_with("framedag_sk_"));

    EXPECT_EQ(doHttp(port, "GET", "/v1/sessions", "", "Bearer " + roFullKey).status,
              200);
    EXPECT_EQ(doHttp(port, "POST", "/v1/sessions", R"({"name":"denied"})",
                     "Bearer " + roFullKey).status,
              403);
    EXPECT_EQ(doHttp(port, "GET", "/v1/api-keys", "", "Bearer " + roFullKey).status,
              403);

    ASSERT_EQ(doHttp(port, "POST", "/v1/api-keys/" + roKeyId + "/revoke", "",
                     "Bearer " + access1).status,
              200);
    EXPECT_EQ(doHttp(port, "GET", "/v1/sessions", "", "Bearer " + roFullKey).status,
              401);

    // 4. OIDC Auth Code exchange (RS256 ID token -> admin scopes)
    auto oidcEx = doHttp(
        port, "POST", "/v1/auth/oidc/exchange",
        json{{"code", "mock-code"}, {"codeVerifier", "mock-verifier"}, {"redirectUri", "http://127.0.0.1:5173/"}}.dump());
    ASSERT_EQ(oidcEx.status, 200) << oidcEx.body;
    auto oidcBody = json::parse(oidcEx.body);
    EXPECT_EQ(oidcBody["user"]["role"], "admin");
    EXPECT_EQ(oidcBody["user"]["kind"], "oidc_user");
    const std::string oidcAccess = oidcBody["accessToken"].get<std::string>();
    EXPECT_EQ(doHttp(port, "GET", "/v1/api-keys", "", "Bearer " + oidcAccess).status,
              200);

    // 5. Direct OIDC Bearer JWT (ES256 -> operator sessions:read only)
    EXPECT_EQ(doHttp(port, "GET", "/v1/sessions", "", "Bearer " + operatorEs256Token).status,
              200);
    EXPECT_EQ(doHttp(port, "POST", "/v1/sessions", R"({"name":"nope"})",
                     "Bearer " + operatorEs256Token).status,
              403);

    // 6. Disallowed email rejected with 403
    const std::string badEmailTok = rsa->signRs256(
        json{{"iss", iss},
             {"aud", "framedag-console"},
             {"sub", "evil"},
             {"email", "eve@evil.com"},
             {"iat", now},
             {"exp", now + 300}},
        "oidc-rsa-1");
    EXPECT_EQ(doHttp(port, "POST", "/v1/auth/oidc/exchange",
                     json{{"idToken", badEmailTok}}.dump()).status,
              403);

    // 7. Internal token consume requires internal Bearer token & prevents replay
    auto sessionRes = doHttp(port, "POST", "/v1/sessions", R"({"name":"jwt-session"})",
                          "Bearer " + access1);
    ASSERT_EQ(sessionRes.status, 200);
    const std::string sessionId = json::parse(sessionRes.body)["_id"].get<std::string>();
    auto tokRes = doHttp(port, "POST", "/v1/sessions/" + sessionId + "/tokens",
                         R"({"user":"alice","role":"presenter"})", "Bearer " + access1);
    ASSERT_EQ(tokRes.status, 200);
    const std::string sessionJwt = tokRes.body;

    // Anonymous call must be rejected!
    EXPECT_EQ(doHttp(port, "POST", "/internal/tokens/consume",
                     json{{"token", sessionJwt}}.dump()).status,
              401);
    // Authenticated internal call succeeds once and rejects replay
    EXPECT_EQ(doHttp(port, "POST", "/internal/tokens/consume",
                     json{{"token", sessionJwt}}.dump(), "Bearer internal-secret-token").status,
              200);
    EXPECT_EQ(doHttp(port, "POST", "/internal/tokens/consume",
                     json{{"token", sessionJwt}}.dump(), "Bearer internal-secret-token").status,
              401);

    // 8. Audit logs captured actions
    auto auditRes = doHttp(port, "GET", "/v1/audit-logs", "", "Bearer " + access1);
    ASSERT_EQ(auditRes.status, 200);
    EXPECT_GE(json::parse(auditRes.body).size(), 4u);

    // 9. Logout revokes cookie2
    EXPECT_EQ(doHttp(port, "POST", "/v1/auth/logout", "", "", cookie2).status,
              200);
    EXPECT_EQ(doHttp(port, "POST", "/v1/auth/refresh", "", "", cookie2).status,
              401);

    server.stop();
}

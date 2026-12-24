// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_AUTH_JWT_H_
#define FRAMEDAG_AUTH_JWT_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace framedag_auth {

struct Ed25519KeyPair {
    std::string kid;
    std::string privatePem;
    std::string publicPem;
    std::string publicRaw32;

    [[nodiscard]] nlohmann::json toPublicJwk() const;

    [[nodiscard]] static Ed25519KeyPair generate(const std::string& kid = "");
    [[nodiscard]] static std::optional<Ed25519KeyPair> fromPrivatePem(const std::string& pem,
                                                        const std::string& kid = "");
    [[nodiscard]] static Ed25519KeyPair loadOrGenerate(const std::string& path);
};

struct DecodedJwt {
    nlohmann::json header;
    nlohmann::json payload;
    std::string signingInput;
    std::string signatureRaw;
};

struct JwtVerifyOptions {
    std::string expectedIssuer;
    std::string expectedAudience;
    std::string expectedType;
    int64_t clockSkewSec = 30;
    bool requireExp = true;
    int64_t nowEpochSec = 0; // 0 = current wall clock
};

[[nodiscard]] std::string signJwtEd25519(const nlohmann::json& payload, const Ed25519KeyPair& keyPair);
[[nodiscard]] std::string signJwtHs256(const nlohmann::json& payload,
                         std::string_view secret,
                         const std::string& kid = "");

[[nodiscard]] std::optional<DecodedJwt> decodeJwtUnverified(std::string_view token);

[[nodiscard]] bool validateJwtClaims(const nlohmann::json& payload,
                       const JwtVerifyOptions& opts,
                       std::string& errorOut);

[[nodiscard]] bool verifyJwtWithJwk(std::string_view token,
                      const nlohmann::json& jwk,
                      const JwtVerifyOptions& opts,
                      nlohmann::json& payloadOut,
                      std::string& errorOut);

[[nodiscard]] bool verifyJwtWithJwks(std::string_view token,
                       const nlohmann::json& jwks,
                       const JwtVerifyOptions& opts,
                       nlohmann::json& payloadOut,
                       std::string& errorOut);

[[nodiscard]] bool verifyJwtHs256(std::string_view token,
                    std::string_view secret,
                    const JwtVerifyOptions& opts,
                    nlohmann::json& payloadOut,
                    std::string& errorOut);

// Helper for tests to extract RSA/EC JWK from generated PEM/EVP keys.
[[nodiscard]] std::optional<nlohmann::json> publicJwkFromPem(const std::string& pem,
                                               const std::string& kid = "",
                                               const std::string& alg = "");

} // namespace framedag_auth

#endif // FRAMEDAG_AUTH_JWT_H_

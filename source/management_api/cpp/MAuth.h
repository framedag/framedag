// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_MANAGEMENT_MAUTH_H_
#define OWT_MANAGEMENT_MAUTH_H_

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace owt_mgmt {

struct MAuthParams {
    std::string realm;
    std::string signatureMethod;
    std::string serviceId;
    std::string cnonce;
    std::string timestamp;
    std::string signature;
    std::string username;
    std::string role;
};

std::string base64Encode(const std::string& input);
std::optional<std::string> base64Decode(const std::string& input);
std::string hmacSha256Hex(const std::string& key, const std::string& message);

std::optional<MAuthParams> parseMAuthHeader(const std::string& header);
std::string calculateClientSignature(const MAuthParams& params, const std::string& key);
bool verifyClientSignature(const MAuthParams& params, const std::string& key);
std::string makeMAuthHeader(const std::string& serviceId,
                            const std::string& key,
                            const std::string& username = "",
                            const std::string& role = "");

std::string createSignedToken(const std::string& tokenId,
                              const std::string& host,
                              bool secure,
                              const std::string& signingKey);
std::optional<nlohmann::json> decodeAndVerifyToken(const std::string& base64Token,
                                                   const std::string& signingKey);

} // namespace owt_mgmt

#endif // OWT_MANAGEMENT_MAUTH_H_

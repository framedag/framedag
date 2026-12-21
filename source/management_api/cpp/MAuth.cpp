// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "MAuth.h"

#include <cctype>
#include <chrono>
#include <random>
#include <vector>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

namespace owt_mgmt {

namespace {

std::string trim(const std::string& s)
{
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string unquote(const std::string& s)
{
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

bool constantTimeEquals(const std::string& a, const std::string& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

} // namespace

std::string base64Encode(const std::string& input)
{
    if (input.empty()) {
        return "";
    }
    const size_t outLen = 4 * ((input.size() + 2) / 3);
    std::string out(outLen, '\0');
    const int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(out.data()),
        reinterpret_cast<const unsigned char*>(input.data()),
        static_cast<int>(input.size()));
    if (written <= 0) {
        return "";
    }
    out.resize(static_cast<size_t>(written));
    return out;
}

std::optional<std::string> base64Decode(const std::string& input)
{
    std::string clean;
    clean.reserve(input.size());
    for (char c : input) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            clean.push_back(c);
        }
    }
    if (clean.empty() || clean.size() % 4 != 0) {
        return std::nullopt;
    }
    size_t pad = 0;
    if (clean.size() >= 1 && clean[clean.size() - 1] == '=') {
        ++pad;
    }
    if (clean.size() >= 2 && clean[clean.size() - 2] == '=') {
        ++pad;
    }
    std::string out((clean.size() / 4) * 3, '\0');
    const int decoded = EVP_DecodeBlock(
        reinterpret_cast<unsigned char*>(out.data()),
        reinterpret_cast<const unsigned char*>(clean.data()),
        static_cast<int>(clean.size()));
    if (decoded < 0) {
        return std::nullopt;
    }
    if (static_cast<size_t>(decoded) < pad) {
        return std::nullopt;
    }
    out.resize(static_cast<size_t>(decoded) - pad);
    return out;
}

std::string hmacSha256Hex(const std::string& key, const std::string& message)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digestLen = 0;
    HMAC(EVP_sha256(),
         key.data(),
         static_cast<int>(key.size()),
         reinterpret_cast<const unsigned char*>(message.data()),
         message.size(),
         digest,
         &digestLen);

    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(digestLen * 2);
    for (unsigned int i = 0; i < digestLen; ++i) {
        hex.push_back(kHex[(digest[i] >> 4) & 0x0F]);
        hex.push_back(kHex[digest[i] & 0x0F]);
    }
    return hex;
}

std::optional<MAuthParams> parseMAuthHeader(const std::string& header)
{
    std::string h = trim(header);
    const std::string prefix = "MAuth ";
    if (h.rfind(prefix, 0) != 0) {
        return std::nullopt;
    }
    h = h.substr(prefix.size());

    MAuthParams params;
    size_t pos = 0;
    while (pos < h.size()) {
        const size_t comma = h.find(',', pos);
        const std::string part =
            trim(comma == std::string::npos ? h.substr(pos) : h.substr(pos, comma - pos));
        pos = (comma == std::string::npos) ? h.size() : (comma + 1);

        const size_t eq = part.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = trim(part.substr(0, eq));
        std::string val = unquote(trim(part.substr(eq + 1)));
        if (key.rfind("mauth_", 0) == 0) {
            key = key.substr(6);
        }

        if (key == "realm") {
            params.realm = val;
        } else if (key == "signature_method") {
            params.signatureMethod = val;
        } else if (key == "serviceid") {
            params.serviceId = val;
        } else if (key == "cnonce") {
            params.cnonce = val;
        } else if (key == "timestamp") {
            params.timestamp = val;
        } else if (key == "signature") {
            params.signature = val;
        } else if (key == "username") {
            params.username = val;
        } else if (key == "role") {
            params.role = val;
        }
    }

    if (params.serviceId.empty() || params.signature.empty() ||
        params.timestamp.empty() || params.cnonce.empty()) {
        return std::nullopt;
    }
    return params;
}

std::string calculateClientSignature(const MAuthParams& params, const std::string& key)
{
    std::string toSign = params.timestamp + "," + params.cnonce;
    if (!params.username.empty() && !params.role.empty()) {
        toSign += "," + params.username + "," + params.role;
    }
    return base64Encode(hmacSha256Hex(key, toSign));
}

bool verifyClientSignature(const MAuthParams& params, const std::string& key)
{
    if (params.signatureMethod != "HMAC_SHA256") {
        return false;
    }
    const std::string expected = calculateClientSignature(params, key);
    return constantTimeEquals(expected, params.signature);
}

std::string makeMAuthHeader(const std::string& serviceId,
                            const std::string& key,
                            const std::string& username,
                            const std::string& role)
{
    const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::random_device rd;
    std::mt19937_64 gen(rd());
    const uint64_t cnonce = gen() % 1000000000ULL;

    MAuthParams params;
    params.realm = "http://marte3.dit.upm.es";
    params.signatureMethod = "HMAC_SHA256";
    params.serviceId = serviceId;
    params.timestamp = std::to_string(nowMs);
    params.cnonce = std::to_string(cnonce);
    params.username = username;
    params.role = role;
    params.signature = calculateClientSignature(params, key);

    std::string hdr = "MAuth realm=\"" + params.realm +
                      "\",mauth_signature_method=HMAC_SHA256" +
                      ",mauth_serviceid=" + params.serviceId +
                      ",mauth_cnonce=" + params.cnonce +
                      ",mauth_timestamp=" + params.timestamp +
                      ",mauth_signature=" + params.signature;
    if (!username.empty() && !role.empty()) {
        hdr += ",mauth_username=" + username + ",mauth_role=" + role;
    }
    return hdr;
}

std::string createSignedToken(const std::string& tokenId,
                              const std::string& host,
                              bool secure,
                              const std::string& signingKey)
{
    const std::string toSign = tokenId + "," + host;
    const std::string signature = base64Encode(hmacSha256Hex(signingKey, toSign));
    nlohmann::json obj = {
        {"tokenId", tokenId},
        {"host", host},
        {"secure", secure},
        {"signature", signature},
    };
    return base64Encode(obj.dump());
}

std::optional<nlohmann::json> decodeAndVerifyToken(const std::string& base64Token,
                                                   const std::string& signingKey)
{
    auto decoded = base64Decode(base64Token);
    if (!decoded) {
        return std::nullopt;
    }
    auto obj = nlohmann::json::parse(*decoded, nullptr, false);
    if (obj.is_discarded() || !obj.is_object()) {
        return std::nullopt;
    }
    if (!obj.contains("tokenId") || !obj.contains("host") || !obj.contains("signature")) {
        return std::nullopt;
    }
    if (!obj["tokenId"].is_string() || !obj["host"].is_string() || !obj["signature"].is_string()) {
        return std::nullopt;
    }
    const std::string tokenId = obj["tokenId"].get<std::string>();
    const std::string host = obj["host"].get<std::string>();
    const std::string providedSig = obj["signature"].get<std::string>();
    const std::string expectedSig = base64Encode(hmacSha256Hex(signingKey, tokenId + "," + host));
    if (!constantTimeEquals(expectedSig, providedSig)) {
        return std::nullopt;
    }
    return obj;
}

} // namespace owt_mgmt

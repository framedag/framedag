// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_MANAGEMENT_API_CONFIG_H_
#define FRAMEDAG_MANAGEMENT_API_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace framedag_mgmt {

struct OidcConfig {
    bool enabled = false;
    std::string issuer;
    std::string jwksUri;
    std::string authorizationEndpoint;
    std::string tokenEndpoint;
    std::string clientId;
    std::string clientSecret;
    std::string redirectUri;
    std::string scopes = "openid profile email";
    std::string roleClaim = "roles";
    std::string adminRoleValue = "framedag-admin";
    std::vector<std::string> allowedEmails;
    std::vector<std::string> defaultScopes = {"sessions:read", "sessions:write", "endpoints:manage", "tokens:create"};
    bool tlsVerify = true;
};

struct ManagementApiConfig {
    std::string httpIp = "127.0.0.1";
    uint16_t httpPort = 3000;
    std::string dbPath = "framedag_management.db";
    std::string clusterManagerAddress;
    std::string mediaHubAddress;
    std::string portalHost = "127.0.0.1:8080";
    bool portalSecure = false;

    // Modern auth configuration (Ed25519 JWT + scrypt admin + prefixed API Keys + OIDC/JWKS)
    std::string issuer = "framedag-management-api";
    std::string signingKeyFile;
    std::string internalToken;
    std::string bootstrapAdminUser = "admin";
    std::string bootstrapAdminPassword;
    std::string bootstrapApiKey;
    int accessTokenTtlSec = 900;
    int refreshTokenTtlSec = 604800;
    int sessionTokenTtlSec = 600;
    std::string corsAllowedOrigin = "*";
    OidcConfig oidc;

    std::string tlsCertFile;
    std::string tlsKeyFile;
    std::string demoDir;

    [[nodiscard]] static ManagementApiConfig loadFromToml(std::string_view path);
};

} // namespace framedag_mgmt

#endif // FRAMEDAG_MANAGEMENT_API_CONFIG_H_

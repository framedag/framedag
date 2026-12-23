// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_PORTAL_CONFIG_H_
#define OWT_PORTAL_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace owt_portal {

struct PortalConfig {
    std::string wsIp = "127.0.0.1";
    uint16_t wsPort = 8080;
    std::string advertiseIp;
    std::string workerId = "portal-1";
    std::string clusterManagerAddress;
    std::string conferenceAddress;
    std::string managementApiAddress;
    std::string jwksUri;
    std::string staticJwksJson;
    std::string jwtIssuer = "owt-management-api";
    std::string internalToken;
    bool enforceOneTimeToken = true;
    bool managementApiTls = false;
    bool managementApiTlsVerify = false;
    std::string reconnectionTicketKey = "owt-cpp20-reconnect-key";
    int reconnectionTicketLifetimeSec = 60;
    std::string tlsCertFile;
    std::string tlsKeyFile;

    [[nodiscard]] static PortalConfig loadFromToml(std::string_view path);
};

} // namespace owt_portal

#endif // OWT_PORTAL_CONFIG_H_

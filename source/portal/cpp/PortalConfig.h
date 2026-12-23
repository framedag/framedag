// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_PORTAL_CONFIG_H_
#define FRAMEDAG_PORTAL_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace framedag_portal {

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
    std::string jwtIssuer = "framedag-management-api";
    std::string internalToken;
    bool enforceOneTimeToken = true;
    bool managementApiTls = false;
    bool managementApiTlsVerify = false;
    std::string reconnectionTicketKey = "framedag-cpp20-reconnect-key";
    int reconnectionTicketLifetimeSec = 60;
    std::string tlsCertFile;
    std::string tlsKeyFile;

    [[nodiscard]] static PortalConfig loadFromToml(std::string_view path);
};

} // namespace framedag_portal

#endif // FRAMEDAG_PORTAL_CONFIG_H_

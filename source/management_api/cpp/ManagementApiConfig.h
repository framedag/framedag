// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_MANAGEMENT_API_CONFIG_H_
#define OWT_MANAGEMENT_API_CONFIG_H_

#include <cstdint>
#include <string>

namespace owt_mgmt {

struct ManagementApiConfig {
    std::string httpIp = "127.0.0.1";
    uint16_t httpPort = 3000;
    std::string dbPath = "owt_management.db";
    std::string clusterManagerAddress;
    std::string conferenceAddress;
    std::string portalHost = "127.0.0.1:8080";
    bool portalSecure = false;
    std::string tokenSigningKey = "owt-cpp20-token-signing-key";
    std::string defaultServiceId = "superService";
    std::string defaultServiceKey = "superServiceKey";
    std::string tlsCertFile;
    std::string tlsKeyFile;
    std::string demoDir;

    static ManagementApiConfig loadFromToml(const std::string& path);
};

} // namespace owt_mgmt

#endif // OWT_MANAGEMENT_API_CONFIG_H_

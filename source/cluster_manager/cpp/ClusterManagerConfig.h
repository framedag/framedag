// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_CLUSTER_MANAGER_CONFIG_H_
#define OWT_CLUSTER_MANAGER_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace owt_cluster {

struct ClusterManagerConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 10080;
    int checkAlivePeriodMs = 1000;
    int checkAliveCount = 3;
    int scheduleReserveTimeMs = 60000;
    std::unordered_map<std::string, std::string> strategies = {
        {"general", "least-used"},
    };

    [[nodiscard]] static ClusterManagerConfig loadFromToml(std::string_view path);
};

} // namespace owt_cluster

#endif // OWT_CLUSTER_MANAGER_CONFIG_H_

// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_CLUSTER_MANAGER_CONFIG_H_
#define FRAMEDAG_CLUSTER_MANAGER_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace framedag_cluster {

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

} // namespace framedag_cluster

#endif // FRAMEDAG_CLUSTER_MANAGER_CONFIG_H_

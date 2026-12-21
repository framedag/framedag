// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "ClusterManagerConfig.h"

#include <toml++/toml.hpp>

namespace owt_cluster {

ClusterManagerConfig ClusterManagerConfig::loadFromToml(const std::string& path)
{
    ClusterManagerConfig cfg;
    auto tbl = toml::parse_file(path);

    if (auto mgr = tbl["manager"].as_table()) {
        if (auto ip = (*mgr)["ip_address"].value<std::string>(); ip && !ip->empty()) {
            cfg.grpcIp = *ip;
        }
        if (auto port = (*mgr)["grpc_port"].value<int64_t>()) {
            cfg.grpcPort = static_cast<uint16_t>(*port);
        }
        if (auto period = (*mgr)["check_alive_interval"].value<int64_t>(); period && *period > 0) {
            cfg.checkAlivePeriodMs = static_cast<int>(*period);
        }
        if (auto count = (*mgr)["check_alive_count"].value<int64_t>(); count && *count > 0) {
            cfg.checkAliveCount = static_cast<int>(*count);
        }
        if (auto reserve = (*mgr)["schedule_reserve_time"].value<int64_t>(); reserve && *reserve > 0) {
            cfg.scheduleReserveTimeMs = static_cast<int>(*reserve);
        }
    }

    if (auto strat = tbl["strategy"].as_table()) {
        for (const auto& [k, v] : *strat) {
            if (auto s = v.value<std::string>(); s && !s->empty()) {
                cfg.strategies[std::string(k.str())] = *s;
            }
        }
    }

    return cfg;
}

} // namespace owt_cluster

// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "AudioAgentConfig.h"

#include <toml++/toml.hpp>

namespace owt_audio {

AudioAgentConfig AudioAgentConfig::loadFromToml(const std::string& path)
{
    AudioAgentConfig cfg;
    auto tbl = toml::parse_file(path);

    if (auto agent = tbl["agent"].as_table()) {
        if (auto ip = (*agent)["ip_address"].value<std::string>(); ip && !ip->empty()) {
            cfg.grpcIp = *ip;
        }
        if (auto p = (*agent)["grpc_port"].value<int64_t>()) {
            cfg.grpcPort = static_cast<uint16_t>(*p);
        }
    }
    if (auto internal = tbl["internal"].as_table()) {
        if (auto ip = (*internal)["ip_address"].value<std::string>(); ip && !ip->empty()) {
            cfg.internalIp = *ip;
        }
        if (auto minP = (*internal)["minport"].value<int64_t>()) {
            cfg.internalMinPort = static_cast<uint16_t>(*minP);
        }
        if (auto maxP = (*internal)["maxport"].value<int64_t>()) {
            cfg.internalMaxPort = static_cast<uint16_t>(*maxP);
        }
    }
    if (auto mix = tbl["mix"].as_table()) {
        if (auto topK = (*mix)["top_k"].value<int64_t>()) {
            cfg.topK = static_cast<int>(*topK);
        }
        if (auto vad = (*mix)["vad_period_ms"].value<int64_t>()) {
            cfg.vadPeriodMs = static_cast<int>(*vad);
        }
    }

    return cfg;
}

} // namespace owt_audio

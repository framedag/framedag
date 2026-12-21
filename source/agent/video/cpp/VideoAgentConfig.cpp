// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "VideoAgentConfig.h"

#include <toml++/toml.hpp>

namespace owt_video {

VideoAgentConfig VideoAgentConfig::loadFromToml(const std::string& path)
{
    VideoAgentConfig cfg;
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
    if (auto video = tbl["video"].as_table()) {
        if (auto m = (*video)["max_input"].value<int64_t>()) {
            cfg.maxInput = static_cast<int>(*m);
        }
        if (auto w = (*video)["default_width"].value<int64_t>()) {
            cfg.defaultWidth = static_cast<uint32_t>(*w);
        }
        if (auto h = (*video)["default_height"].value<int64_t>()) {
            cfg.defaultHeight = static_cast<uint32_t>(*h);
        }
        if (auto fps = (*video)["default_framerate"].value<int64_t>()) {
            cfg.defaultFramerate = static_cast<uint32_t>(*fps);
        }
        if (auto kf = (*video)["default_keyframe_interval"].value<int64_t>()) {
            cfg.defaultKeyFrameInterval = static_cast<uint32_t>(*kf);
        }
    }

    return cfg;
}

} // namespace owt_video

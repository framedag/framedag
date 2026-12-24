// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "ConferenceAgentConfig.h"

#include <toml++/toml.hpp>

namespace framedag_conference {

ConferenceAgentConfig ConferenceAgentConfig::loadFromToml(std::string_view path)
{
    ConferenceAgentConfig cfg;
    auto tbl = toml::parse_file(path);

    if (auto agent = tbl["agent"].as_table()) {
        if (auto ip = (*agent)["ip_address"].value<std::string>(); ip && !ip->empty()) {
            cfg.grpcIp = *ip;
        }
        if (auto port = (*agent)["grpc_port"].value<int64_t>()) {
            cfg.grpcPort = static_cast<uint16_t>(*port);
        }
        if (auto id = (*agent)["worker_id"].value<std::string>(); id && !id->empty()) {
            cfg.workerId = *id;
        }
    }
    if (auto cluster = tbl["cluster"].as_table()) {
        if (auto addr = (*cluster)["manager_address"].value<std::string>()) {
            cfg.clusterManagerAddress = *addr;
        }
    }
    if (auto media = tbl["media"].as_table()) {
        if (auto w = (*media)["webrtc_address"].value<std::string>()) {
            cfg.webrtcAgentAddress = *w;
        }
        if (auto a = (*media)["audio_address"].value<std::string>()) {
            cfg.audioAgentAddress = *a;
        }
        if (auto v = (*media)["video_address"].value<std::string>()) {
            cfg.videoAgentAddress = *v;
        }
        if (auto p = (*media)["platform_address"].value<std::string>()) {
            cfg.platformAgentAddress = *p;
        }
    }
    if (auto conf = tbl["conference"].as_table()) {
        if (auto views = (*conf)["default_mix_views"].as_array()) {
            cfg.defaultMixViews.clear();
            for (const auto& elem : *views) {
                if (auto s = elem.value<std::string>(); s && !s->empty()) {
                    cfg.defaultMixViews.push_back(*s);
                }
            }
        }
    }

    return cfg;
}

} // namespace framedag_conference

// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "WebRtcAgentConfig.h"

#include <toml++/toml.hpp>

namespace owt_webrtc {

WebRtcAgentConfig WebRtcAgentConfig::loadFromToml(const std::string& path)
{
    WebRtcAgentConfig cfg;
    auto tbl = toml::parse_file(path);

    if (auto agent = tbl["agent"].as_table()) {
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
    if (auto webrtc = tbl["webrtc"].as_table()) {
        if (auto minP = (*webrtc)["minport"].value<int64_t>()) {
            cfg.webrtcMinPort = static_cast<uint16_t>(*minP);
        }
        if (auto maxP = (*webrtc)["maxport"].value<int64_t>()) {
            cfg.webrtcMaxPort = static_cast<uint16_t>(*maxP);
        }
        if (auto stun = (*webrtc)["stunserver"].value<std::string>()) {
            cfg.stunServer = *stun;
        }
        if (auto stunP = (*webrtc)["stunport"].value<int64_t>()) {
            cfg.stunPort = static_cast<uint16_t>(*stunP);
        }
        if (auto turn = (*webrtc)["turnserver"].value<std::string>()) {
            cfg.turnServer = *turn;
        }
        if (auto turnP = (*webrtc)["turnport"].value<int64_t>()) {
            cfg.turnPort = static_cast<uint16_t>(*turnP);
        }
        if (auto turnU = (*webrtc)["turnusername"].value<std::string>()) {
            cfg.turnUsername = *turnU;
        }
        if (auto turnPass = (*webrtc)["turnpassword"].value<std::string>()) {
            cfg.turnPassword = *turnPass;
        }
        if (auto turnTr = (*webrtc)["turntransport"].value<std::string>(); turnTr && !turnTr->empty()) {
            cfg.turnTransport = *turnTr;
        }
        if (auto lb = (*webrtc)["include_loopback"].value<bool>()) {
            cfg.includeLoopback = *lb;
        }
    }

    return cfg;
}

} // namespace owt_webrtc

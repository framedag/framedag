// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_WEBRTC_AGENT_CONFIG_H_
#define OWT_WEBRTC_AGENT_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace owt_webrtc {

struct WebRtcAgentConfig {
    std::string listenIp = "127.0.0.1";
    uint16_t grpcPort = 50051;

    std::string internalIp = "127.0.0.1";
    uint16_t internalMinPort = 0;
    uint16_t internalMaxPort = 0;

    uint16_t webrtcMinPort = 0;
    uint16_t webrtcMaxPort = 0;
    std::string stunServer;
    uint16_t stunPort = 0;
    std::string turnServer;
    uint16_t turnPort = 0;
    std::string turnUsername;
    std::string turnPassword;
    std::string turnTransport = "udp";
    bool includeLoopback = false;

    [[nodiscard]] static WebRtcAgentConfig loadFromToml(std::string_view path);
};

} // namespace owt_webrtc

#endif // OWT_WEBRTC_AGENT_CONFIG_H_

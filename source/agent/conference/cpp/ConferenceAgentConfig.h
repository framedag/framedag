// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_CONFERENCE_AGENT_CONFIG_H_
#define OWT_CONFERENCE_AGENT_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace owt_conference {

struct ConferenceAgentConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50054;
    std::string clusterManagerAddress;
    std::string webrtcAgentAddress;
    std::string audioAgentAddress;
    std::string videoAgentAddress;
    std::string recordingAgentAddress;
    std::string streamingAgentAddress;
    std::string analyticsAgentAddress;
    std::string sipGatewayAddress;
    std::string internalIp = "127.0.0.1";
    std::string tlsCertFile;
    std::string tlsKeyFile;
    std::string tlsCaFile;
    std::string workerId = "conference-1";
    std::vector<std::string> defaultMixViews = {"common"};

    [[nodiscard]] static ConferenceAgentConfig loadFromToml(std::string_view path);
};

} // namespace owt_conference

#endif // OWT_CONFERENCE_AGENT_CONFIG_H_

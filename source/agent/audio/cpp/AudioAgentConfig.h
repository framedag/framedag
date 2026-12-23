// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_AUDIO_AGENT_CONFIG_H_
#define OWT_AUDIO_AGENT_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace owt_audio {

struct AudioAgentConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50052;
    std::string internalIp = "127.0.0.1";
    uint16_t internalMinPort = 0;
    uint16_t internalMaxPort = 0;
    int topK = 0;
    int vadPeriodMs = 1000;

    [[nodiscard]] static AudioAgentConfig loadFromToml(std::string_view path);
};

} // namespace owt_audio

#endif // OWT_AUDIO_AGENT_CONFIG_H_

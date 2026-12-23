// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_VIDEO_AGENT_CONFIG_H_
#define OWT_VIDEO_AGENT_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace owt_video {

struct VideoAgentConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50053;
    std::string internalIp = "127.0.0.1";
    uint16_t internalMinPort = 0;
    uint16_t internalMaxPort = 0;
    int maxInput = 16;
    uint32_t defaultWidth = 640;
    uint32_t defaultHeight = 480;
    uint32_t defaultFramerate = 30;
    uint32_t defaultKeyFrameInterval = 2;

    [[nodiscard]] static VideoAgentConfig loadFromToml(std::string_view path);
};

} // namespace owt_video

#endif // OWT_VIDEO_AGENT_CONFIG_H_

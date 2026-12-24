// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_MEDIA_HUB_CONFIG_H_
#define FRAMEDAG_MEDIA_HUB_CONFIG_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace framedag_media_hub {

struct MediaHubConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50054;
    std::string clusterManagerAddress;
    std::string webrtcAgentAddress;
    std::string audioAgentAddress;
    std::string videoAgentAddress;
    std::string recordingAgentAddress;
    std::string streamingAgentAddress;
    std::string analyticsAgentAddress;
    std::string platformAgentAddress;
    std::string sipGatewayAddress;
    std::string internalIp = "127.0.0.1";
    std::string tlsCertFile;
    std::string tlsKeyFile;
    std::string tlsCaFile;
    std::string workerId = "media-hub-1";
    std::vector<std::string> defaultMixViews = {"common"};

    [[nodiscard]] static MediaHubConfig loadFromToml(std::string_view path);
};

} // namespace framedag_media_hub

#endif // FRAMEDAG_MEDIA_HUB_CONFIG_H_

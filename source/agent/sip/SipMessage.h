// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_SIP_MESSAGE_H_
#define FRAMEDAG_SIP_MESSAGE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace framedag_sip {

struct SipUri {
    std::string user;
    std::string host;
    uint16_t port = 5060;
};

struct SipMessage {
    bool isRequest = true;
    std::string method;       // INVITE, ACK, BYE, CANCEL, OPTIONS, REGISTER
    std::string requestUri;
    int statusCode = 0;       // 100, 180, 200, 486, etc.
    std::string reasonPhrase;
    std::vector<std::pair<std::string, std::string>> headers; // preserved order/case
    std::string body;

    [[nodiscard]] std::string getHeader(std::string_view name) const;
    [[nodiscard]] std::string_view getHeaderView(std::string_view name) const noexcept;
    void setHeader(std::string_view name, std::string_view value);
    void addHeader(std::string_view name, std::string_view value);
};

struct SipSdpInfo {
    std::string connectionIp;
    uint16_t audioPort = 0;
    uint16_t videoPort = 0;
    std::vector<int> audioPayloadTypes;
    std::vector<int> videoPayloadTypes;
};

std::optional<SipUri> parseSipUri(std::string_view uri);
std::optional<SipMessage> parseSipMessage(std::string_view raw);
std::string serializeSipMessage(const SipMessage& msg);

[[nodiscard]] std::string buildSipSdp(std::string_view ip,
                                      uint16_t audioPort,
                                      uint16_t videoPort,
                                      std::string_view sessionName = "FrameDAG SIP Gateway");
[[nodiscard]] SipSdpInfo parseSipSdp(std::string_view sdp);

[[nodiscard]] std::string computeMd5Hex(std::string_view input);
[[nodiscard]] std::string buildDigestAuthHeader(std::string_view username,
                                                std::string_view password,
                                                std::string_view realm,
                                                std::string_view nonce,
                                                std::string_view method,
                                                std::string_view uri);

} // namespace framedag_sip

#endif // FRAMEDAG_SIP_MESSAGE_H_

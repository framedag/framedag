// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_SIP_MESSAGE_H_
#define OWT_SIP_MESSAGE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace owt_sip {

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

    std::string getHeader(std::string_view name) const;
    void setHeader(const std::string& name, const std::string& value);
    void addHeader(const std::string& name, const std::string& value);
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

std::string buildSipSdp(const std::string& ip,
                        uint16_t audioPort,
                        uint16_t videoPort,
                        const std::string& sessionName = "OWT SIP Gateway");
SipSdpInfo parseSipSdp(std::string_view sdp);

std::string computeMd5Hex(std::string_view input);
std::string buildDigestAuthHeader(const std::string& username,
                                  const std::string& password,
                                  const std::string& realm,
                                  const std::string& nonce,
                                  const std::string& method,
                                  const std::string& uri);

} // namespace owt_sip

#endif // OWT_SIP_MESSAGE_H_

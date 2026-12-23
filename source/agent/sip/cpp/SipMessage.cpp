// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "SipMessage.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string_view>

#include <openssl/evp.h>

namespace owt_sip {

namespace {

std::string toLower(std::string_view sv)
{
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trim(std::string_view sv)
{
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

bool iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

template <typename T>
std::optional<T> parseUnsigned(std::string_view text)
{
    if (text.empty()) {
        return std::nullopt;
    }
    T value{};
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::string expandCompactHeader(std::string_view name)
{
    if (name.size() == 1) {
        switch (std::tolower(static_cast<unsigned char>(name[0]))) {
            case 'v': return "Via";
            case 'f': return "From";
            case 't': return "To";
            case 'i': return "Call-ID";
            case 'm': return "Contact";
            case 'l': return "Content-Length";
            case 'c': return "Content-Type";
            default: break;
        }
    }
    return std::string(name);
}

} // namespace

std::string SipMessage::getHeader(std::string_view name) const
{
    for (const auto& [k, v] : headers) {
        if (iequals(k, name)) {
            return v;
        }
    }
    return {};
}

void SipMessage::setHeader(std::string_view name, std::string_view value)
{
    for (auto& [k, v] : headers) {
        if (iequals(k, name)) {
            v = std::string(value);
            return;
        }
    }
    headers.emplace_back(name, value);
}

void SipMessage::addHeader(std::string_view name, std::string_view value)
{
    headers.emplace_back(name, value);
}

std::optional<SipUri> parseSipUri(std::string_view uri)
{
    std::string s = trim(uri);
    const size_t lt = s.find('<');
    const size_t gt = s.find('>');
    if (lt != std::string::npos && gt != std::string::npos && gt > lt) {
        s = s.substr(lt + 1, gt - lt - 1);
    }
    const size_t semi = s.find(';');
    if (semi != std::string::npos) {
        s = s.substr(0, semi);
    }
    if (toLower(s.substr(0, 4)) == "sip:") {
        s = s.substr(4);
    } else if (toLower(s.substr(0, 5)) == "sips:") {
        s = s.substr(5);
    } else {
        return std::nullopt;
    }

    SipUri out;
    const size_t at = s.find('@');
    std::string hostPort = s;
    if (at != std::string::npos) {
        out.user = s.substr(0, at);
        hostPort = s.substr(at + 1);
    }
    const size_t colon = hostPort.rfind(':');
    if (colon != std::string::npos) {
        out.host = hostPort.substr(0, colon);
        if (const auto port = parseUnsigned<uint16_t>(hostPort.substr(colon + 1))) {
            out.port = *port;
        } else {
            out.port = 5060;
        }
    } else {
        out.host = hostPort;
        out.port = 5060;
    }
    if (out.host.empty()) {
        return std::nullopt;
    }
    return out;
}

std::optional<SipMessage> parseSipMessage(std::string_view raw)
{
    size_t headerEnd = raw.find("\r\n\r\n");
    size_t delimLen = 4;
    if (headerEnd == std::string_view::npos) {
        headerEnd = raw.find("\n\n");
        delimLen = 2;
    }
    if (headerEnd == std::string_view::npos) {
        return std::nullopt;
    }

    std::string headerBlock(raw.substr(0, headerEnd));
    SipMessage msg;
    msg.body = std::string(raw.substr(headerEnd + delimLen));

    std::istringstream iss(headerBlock);
    std::string line;
    if (!std::getline(iss, line)) {
        return std::nullopt;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) {
        return std::nullopt;
    }

    if (line.starts_with("SIP/2.0 ")) {
        msg.isRequest = false;
        std::istringstream ls(line);
        std::string ver;
        ls >> ver >> msg.statusCode;
        std::getline(ls, msg.reasonPhrase);
        msg.reasonPhrase = trim(msg.reasonPhrase);
    } else {
        msg.isRequest = true;
        std::istringstream ls(line);
        std::string ver;
        ls >> msg.method >> msg.requestUri >> ver;
        if (msg.method.empty() || msg.requestUri.empty() || !ver.starts_with("SIP/")) {
            return std::nullopt;
        }
    }

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = expandCompactHeader(trim(line.substr(0, colon)));
        const std::string val = trim(line.substr(colon + 1));
        msg.headers.emplace_back(key, val);
    }

    if (const std::string clStr = msg.getHeader("Content-Length"); !clStr.empty()) {
        if (const auto cl = parseUnsigned<size_t>(clStr); cl && msg.body.size() > *cl) {
            msg.body.resize(*cl);
        }
    }
    return msg;
}

std::string serializeSipMessage(const SipMessage& msg)
{
    std::ostringstream oss;
    if (msg.isRequest) {
        oss << msg.method << " " << msg.requestUri << " SIP/2.0\r\n";
    } else {
        oss << "SIP/2.0 " << msg.statusCode << " " << msg.reasonPhrase << "\r\n";
    }

    bool hasContentLength = false;
    for (const auto& [k, v] : msg.headers) {
        if (iequals(k, "Content-Length")) {
            hasContentLength = true;
            oss << "Content-Length: " << msg.body.size() << "\r\n";
        } else {
            oss << k << ": " << v << "\r\n";
        }
    }
    if (!hasContentLength) {
        oss << "Content-Length: " << msg.body.size() << "\r\n";
    }
    oss << "\r\n";
    oss << msg.body;
    return oss.str();
}

std::string buildSipSdp(const std::string& ip,
                        uint16_t audioPort,
                        uint16_t videoPort,
                        const std::string& sessionName)
{
    std::ostringstream oss;
    oss << "v=0\r\n"
        << "o=- 100001 100001 IN IP4 " << ip << "\r\n"
        << "s=" << sessionName << "\r\n"
        << "c=IN IP4 " << ip << "\r\n"
        << "t=0 0\r\n";
    if (audioPort > 0) {
        oss << "m=audio " << audioPort << " RTP/AVP 0 8 111\r\n"
            << "a=rtpmap:0 PCMU/8000\r\n"
            << "a=rtpmap:8 PCMA/8000\r\n"
            << "a=rtpmap:111 opus/48000/2\r\n"
            << "a=sendrecv\r\n";
    }
    if (videoPort > 0) {
        oss << "m=video " << videoPort << " RTP/AVP 96 97\r\n"
            << "a=rtpmap:96 VP8/90000\r\n"
            << "a=rtpmap:97 H264/90000\r\n"
            << "a=sendrecv\r\n";
    }
    return oss.str();
}

SipSdpInfo parseSipSdp(std::string_view sdp)
{
    SipSdpInfo info;
    std::istringstream iss(std::string(sdp), std::ios::in);
    std::string line;
    std::string section;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.starts_with("c=IN IP4 ")) {
            info.connectionIp = trim(line.substr(9));
        } else if (line.starts_with("m=audio ")) {
            section = "audio";
            std::istringstream ls(line.substr(8));
            int port = 0;
            std::string proto;
            ls >> port >> proto;
            if (port > 0) info.audioPort = static_cast<uint16_t>(port);
            int pt = 0;
            while (ls >> pt) info.audioPayloadTypes.push_back(pt);
        } else if (line.starts_with("m=video ")) {
            section = "video";
            std::istringstream ls(line.substr(8));
            int port = 0;
            std::string proto;
            ls >> port >> proto;
            if (port > 0) info.videoPort = static_cast<uint16_t>(port);
            int pt = 0;
            while (ls >> pt) info.videoPayloadTypes.push_back(pt);
        } else if (line.starts_with("m=")) {
            section.clear();
        }
    }
    return info;
}

std::string computeMd5Hex(std::string_view input)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    EVP_Digest(input.data(), input.size(), digest, &len, EVP_md5(), nullptr);
    std::ostringstream oss;
    for (unsigned int i = 0; i < len; ++i) {
        oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(digest[i]);
    }
    return oss.str();
}

std::string buildDigestAuthHeader(const std::string& username,
                                  const std::string& password,
                                  const std::string& realm,
                                  const std::string& nonce,
                                  const std::string& method,
                                  const std::string& uri)
{
    const std::string ha1 = computeMd5Hex(username + ":" + realm + ":" + password);
    const std::string ha2 = computeMd5Hex(method + ":" + uri);
    const std::string response = computeMd5Hex(ha1 + ":" + nonce + ":" + ha2);
    return "Digest username=\"" + username + "\", realm=\"" + realm +
           "\", nonce=\"" + nonce + "\", uri=\"" + uri +
           "\", response=\"" + response + "\", algorithm=MD5";
}

} // namespace owt_sip

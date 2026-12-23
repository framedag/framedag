// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "SipMessage.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include <openssl/evp.h>

namespace owt_sip {

namespace {

bool startsWithICase(std::string_view text, std::string_view prefix) noexcept
{
    return text.size() >= prefix.size() &&
           std::ranges::equal(prefix, text.substr(0, prefix.size()),
                              [](unsigned char a, unsigned char b) {
                                  return std::tolower(a) == std::tolower(b);
                              });
}

std::string_view trimView(std::string_view sv) noexcept
{
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return sv.substr(start, end - start);
}

std::string trim(std::string_view sv)
{
    return std::string(trimView(sv));
}

bool iequals(std::string_view a, std::string_view b) noexcept
{
    return a.size() == b.size() &&
           std::ranges::equal(a, b, [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

template <typename T>
std::optional<T> parseUnsigned(std::string_view text) noexcept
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

bool nextLine(std::string_view& rest, std::string_view& line) noexcept
{
    if (rest.empty()) {
        return false;
    }
    const size_t nl = rest.find('\n');
    if (nl == std::string_view::npos) {
        line = rest;
        rest = {};
    } else {
        line = rest.substr(0, nl);
        rest.remove_prefix(nl + 1);
    }
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    return true;
}

bool isSpace(char c) noexcept
{
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

std::vector<std::string_view> splitTokens(std::string_view line)
{
    std::vector<std::string_view> tokens;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && isSpace(line[i])) {
            ++i;
        }
        const size_t start = i;
        while (i < line.size() && !isSpace(line[i])) {
            ++i;
        }
        if (i > start) {
            tokens.push_back(line.substr(start, i - start));
        }
    }
    return tokens;
}

void appendUnsigned(std::string& out, uint64_t value)
{
    std::array<char, 32> buf{};
    const auto [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    if (ec == std::errc{}) {
        out.append(buf.data(), static_cast<size_t>(ptr - buf.data()));
    }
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

std::string_view SipMessage::getHeaderView(std::string_view name) const noexcept
{
    for (const auto& [key, value] : headers) {
        if (iequals(key, name)) {
            return value;
        }
    }
    return {};
}

std::string SipMessage::getHeader(std::string_view name) const
{
    return std::string(getHeaderView(name));
}

void SipMessage::setHeader(std::string_view name, std::string_view value)
{
    for (auto& [key, current] : headers) {
        if (iequals(key, name)) {
            current.assign(value);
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
    std::string_view s = trimView(uri);
    const size_t lt = s.find('<');
    const size_t gt = s.find('>');
    if (lt != std::string_view::npos && gt != std::string_view::npos && gt > lt) {
        s = s.substr(lt + 1, gt - lt - 1);
    }
    if (const size_t semi = s.find(';'); semi != std::string_view::npos) {
        s = s.substr(0, semi);
    }
    if (startsWithICase(s, "sip:")) {
        s.remove_prefix(4);
    } else if (startsWithICase(s, "sips:")) {
        s.remove_prefix(5);
    } else {
        return std::nullopt;
    }

    SipUri out;
    const size_t at = s.find('@');
    std::string_view hostPort = s;
    if (at != std::string_view::npos) {
        out.user = std::string(s.substr(0, at));
        hostPort = s.substr(at + 1);
    }
    const size_t colon = hostPort.rfind(':');
    if (colon != std::string_view::npos) {
        out.host = std::string(hostPort.substr(0, colon));
        if (const auto port = parseUnsigned<uint16_t>(hostPort.substr(colon + 1))) {
            out.port = *port;
        } else {
            out.port = 5060;
        }
    } else {
        out.host = std::string(hostPort);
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

    SipMessage msg;
    msg.body.assign(raw.substr(headerEnd + delimLen));

    std::string_view rest = raw.substr(0, headerEnd);
    std::string_view line;
    if (!nextLine(rest, line) || line.empty()) {
        return std::nullopt;
    }

    if (line.starts_with("SIP/2.0 ")) {
        msg.isRequest = false;
        const std::string_view statusLine = trimView(line.substr(8));
        const size_t sep = statusLine.find_first_of(" \t");
        const std::string_view codeToken =
            sep == std::string_view::npos ? statusLine : statusLine.substr(0, sep);
        if (const auto code = parseUnsigned<int>(codeToken)) {
            msg.statusCode = *code;
        }
        if (sep != std::string_view::npos) {
            msg.reasonPhrase = trim(statusLine.substr(sep + 1));
        }
    } else {
        msg.isRequest = true;
        const auto tokens = splitTokens(line);
        if (tokens.size() < 3) {
            return std::nullopt;
        }
        msg.method.assign(tokens[0]);
        msg.requestUri.assign(tokens[1]);
        if (msg.method.empty() || msg.requestUri.empty() || !tokens[2].starts_with("SIP/")) {
            return std::nullopt;
        }
    }

    while (nextLine(rest, line)) {
        if (line.empty()) {
            continue;
        }
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        std::string key = expandCompactHeader(trimView(line.substr(0, colon)));
        std::string val = trim(line.substr(colon + 1));
        msg.headers.emplace_back(std::move(key), std::move(val));
    }

    if (const std::string_view clStr = msg.getHeaderView("Content-Length"); !clStr.empty()) {
        if (const auto cl = parseUnsigned<size_t>(clStr); cl && msg.body.size() > *cl) {
            msg.body.resize(*cl);
        }
    }
    return msg;
}

std::string serializeSipMessage(const SipMessage& msg)
{
    std::string out;
    out.reserve(512 + msg.body.size());
    if (msg.isRequest) {
        out += msg.method;
        out += ' ';
        out += msg.requestUri;
        out += " SIP/2.0\r\n";
    } else {
        out += "SIP/2.0 ";
        appendUnsigned(out, static_cast<uint64_t>(msg.statusCode));
        out += ' ';
        out += msg.reasonPhrase;
        out += "\r\n";
    }

    bool hasContentLength = false;
    for (const auto& [key, value] : msg.headers) {
        if (iequals(key, "Content-Length")) {
            hasContentLength = true;
            out += "Content-Length: ";
            appendUnsigned(out, msg.body.size());
            out += "\r\n";
        } else {
            out += key;
            out += ": ";
            out += value;
            out += "\r\n";
        }
    }
    if (!hasContentLength) {
        out += "Content-Length: ";
        appendUnsigned(out, msg.body.size());
        out += "\r\n";
    }
    out += "\r\n";
    out += msg.body;
    return out;
}

std::string buildSipSdp(std::string_view ip,
                        uint16_t audioPort,
                        uint16_t videoPort,
                        std::string_view sessionName)
{
    std::string out;
    out.reserve(512);
    out += "v=0\r\no=- 100001 100001 IN IP4 ";
    out += ip;
    out += "\r\ns=";
    out += sessionName;
    out += "\r\nc=IN IP4 ";
    out += ip;
    out += "\r\nt=0 0\r\n";
    if (audioPort > 0) {
        out += "m=audio ";
        appendUnsigned(out, audioPort);
        out += " RTP/AVP 0 8 111\r\n"
               "a=rtpmap:0 PCMU/8000\r\n"
               "a=rtpmap:8 PCMA/8000\r\n"
               "a=rtpmap:111 opus/48000/2\r\n"
               "a=sendrecv\r\n";
    }
    if (videoPort > 0) {
        out += "m=video ";
        appendUnsigned(out, videoPort);
        out += " RTP/AVP 96 97\r\n"
               "a=rtpmap:96 VP8/90000\r\n"
               "a=rtpmap:97 H264/90000\r\n"
               "a=sendrecv\r\n";
    }
    return out;
}

SipSdpInfo parseSipSdp(std::string_view sdp)
{
    SipSdpInfo info;
    std::string_view rest = sdp;
    std::string_view line;
    while (nextLine(rest, line)) {
        if (line.starts_with("c=IN IP4 ")) {
            info.connectionIp = trim(line.substr(9));
            continue;
        }
        bool isAudio = false;
        if (line.starts_with("m=audio ")) {
            isAudio = true;
        } else if (!line.starts_with("m=video ")) {
            continue;
        }
        const auto tokens = splitTokens(line.substr(8));
        if (tokens.size() < 2) {
            continue;
        }
        if (const auto port = parseUnsigned<int>(tokens[0]); port && *port > 0) {
            const auto value = static_cast<uint16_t>(*port);
            if (isAudio) {
                info.audioPort = value;
            } else {
                info.videoPort = value;
            }
        }
        auto& payloadTypes = isAudio ? info.audioPayloadTypes : info.videoPayloadTypes;
        for (size_t i = 2; i < tokens.size(); ++i) {
            const auto pt = parseUnsigned<int>(tokens[i]);
            if (!pt) {
                break;
            }
            payloadTypes.push_back(*pt);
        }
    }
    return info;
}

std::string computeMd5Hex(std::string_view input)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int len = 0;
    if (EVP_Digest(input.data(), input.size(), digest.data(), &len, EVP_md5(), nullptr) != 1) {
        return {};
    }
    constexpr char kHexDigits[] = "0123456789abcdef";
    std::string out(len * 2, '\0');
    for (unsigned int i = 0; i < len; ++i) {
        out[i * 2] = kHexDigits[digest[i] >> 4];
        out[i * 2 + 1] = kHexDigits[digest[i] & 0x0F];
    }
    return out;
}

std::string buildDigestAuthHeader(std::string_view username,
                                  std::string_view password,
                                  std::string_view realm,
                                  std::string_view nonce,
                                  std::string_view method,
                                  std::string_view uri)
{
    std::string ha1Input;
    ha1Input.reserve(username.size() + realm.size() + password.size() + 2);
    ha1Input += username;
    ha1Input += ':';
    ha1Input += realm;
    ha1Input += ':';
    ha1Input += password;
    const std::string ha1 = computeMd5Hex(ha1Input);

    std::string ha2Input;
    ha2Input.reserve(method.size() + uri.size() + 1);
    ha2Input += method;
    ha2Input += ':';
    ha2Input += uri;
    const std::string ha2 = computeMd5Hex(ha2Input);

    std::string responseInput;
    responseInput.reserve(ha1.size() + nonce.size() + ha2.size() + 2);
    responseInput += ha1;
    responseInput += ':';
    responseInput += nonce;
    responseInput += ':';
    responseInput += ha2;
    const std::string response = computeMd5Hex(responseInput);

    std::string out;
    out.reserve(128 + username.size() + realm.size() + nonce.size() + uri.size() + response.size());
    out += "Digest username=\"";
    out += username;
    out += "\", realm=\"";
    out += realm;
    out += "\", nonce=\"";
    out += nonce;
    out += "\", uri=\"";
    out += uri;
    out += "\", response=\"";
    out += response;
    out += "\", algorithm=MD5";
    return out;
}

} // namespace owt_sip

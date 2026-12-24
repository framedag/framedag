// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_TEST_NET_H_
#define FRAMEDAG_TEST_NET_H_

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXSocketTLSOptions.h>
#include <ixwebsocket/IXWebSocket.h>
#include <nlohmann/json.hpp>

namespace framedag_test {

struct HttpResponseData {
    int status = 0;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string error;

    [[nodiscard]] std::string header(std::string_view name) const
    {
        const auto it = std::ranges::find_if(headers, [&](const auto& entry) {
            return entry.first.size() == name.size() &&
                   std::ranges::equal(entry.first, name, [](unsigned char a, unsigned char b) {
                       return std::tolower(a) == std::tolower(b);
                   });
        });
        return it == headers.end() ? std::string{} : it->second;
    }
};

inline HttpResponseData httpRequest(
    uint16_t port,
    std::string_view method,
    const std::string& target,
    const std::string& body = "",
    const std::vector<std::pair<std::string, std::string>>& extraHeaders = {},
    bool tls = false,
    bool tlsVerify = false,
    int timeoutMs = 5000)
{
    HttpResponseData out;
    ix::HttpClient client;
    if (tls) {
        ix::SocketTLSOptions tlsOpts;
        tlsOpts.tls = true;
        tlsOpts.caFile = tlsVerify ? "SYSTEM" : "NONE";
        client.setTLSOptions(tlsOpts);
    }

    auto args = client.createRequest();
    args->connectTimeout = std::max(1, (timeoutMs + 999) / 1000);
    args->transferTimeout = std::max(1, (timeoutMs + 999) / 1000);
    args->followRedirects = false;
    args->compress = false;
    args->extraHeaders["Accept"] = "*/*";
    // IXWebSocket's HTTP client always synthesizes an Origin header; make it
    // explicit so callers and CORS checks see a deterministic value.
    args->extraHeaders["Origin"] = std::string(tls ? "https://" : "http://") +
                                   "127.0.0.1:" + std::to_string(port);
    args->extraHeaders["User-Agent"] = "framedag-cpp20-test/1.0";
    for (const auto& [name, value] : extraHeaders) {
        args->extraHeaders[name] = value;
    }

    std::string verb(method);
    std::ranges::transform(verb, verb.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    const std::string url =
        std::string(tls ? "https://" : "http://") + "127.0.0.1:" + std::to_string(port) + target;
    const auto response = client.request(url, verb, body, args);
    if (!response) {
        out.error = "HTTP request failed";
        return out;
    }
    if (response->errorCode != ix::HttpErrorCode::Ok) {
        out.error = response->errorMsg.empty() ? "HTTP transfer error" : response->errorMsg;
        return out;
    }
    out.status = response->statusCode;
    out.body = response->body;
    out.headers.assign(response->headers.begin(), response->headers.end());
    return out;
}

class TestWsClient {
public:
    explicit TestWsClient(uint16_t port,
                          bool tls = false,
                          bool tlsVerify = false,
                          const std::string& path = "/")
    {
        m_ws.disableAutomaticReconnection();
        m_ws.setHandshakeTimeout(5);
        if (tls) {
            ix::SocketTLSOptions tlsOpts;
            tlsOpts.tls = true;
            tlsOpts.caFile = tlsVerify ? "SYSTEM" : "NONE";
            m_ws.setTLSOptions(tlsOpts);
        }
        m_ws.setUrl(std::string(tls ? "wss://" : "ws://") + "127.0.0.1:" +
                    std::to_string(port) + path);
        m_ws.setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
            handleMessage(*msg);
        });
        m_ws.start();

        std::unique_lock lock(m_mutex);
        if (!m_cv.wait_for(lock, std::chrono::seconds(5), [&] {
                return m_opened || m_closed;
            })) {
            throw std::runtime_error("WebSocket connect timed out");
        }
        if (!m_opened) {
            throw std::runtime_error("WebSocket connect failed: " + m_error);
        }
    }

    ~TestWsClient()
    {
        close();
    }

    TestWsClient(const TestWsClient&) = delete;
    TestWsClient& operator=(const TestWsClient&) = delete;

    void send(const nlohmann::json& message)
    {
        m_ws.send(message.dump());
    }

    void close()
    {
        if (!m_closeRequested.exchange(true, std::memory_order_acq_rel)) {
            m_ws.stop();
        }
    }

    nlohmann::json readNext(int timeoutMs = 4000)
    {
        std::unique_lock lock(m_mutex);
        if (!m_pending.empty()) {
            nlohmann::json out = std::move(m_pending.front());
            m_pending.pop_front();
            return out;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        m_cv.wait_until(lock, deadline, [&] {
            return !m_incoming.empty() || m_closed;
        });
        if (m_incoming.empty()) {
            throw std::runtime_error(m_closed ? "WebSocket closed: " + m_error
                                              : "Timed out waiting for WebSocket message");
        }
        nlohmann::json out = std::move(m_incoming.front());
        m_incoming.pop_front();
        return out;
    }

    nlohmann::json waitForReply(int reqId, int maxMsgs = 16)
    {
        std::deque<nlohmann::json> saved;
        for (int i = 0; i < maxMsgs; ++i) {
            nlohmann::json msg = readNext();
            if (msg.contains("id") && msg["id"].is_number_integer() &&
                msg["id"].get<int>() == reqId) {
                std::scoped_lock lock(m_mutex);
                for (auto& item : saved) {
                    m_pending.push_back(std::move(item));
                }
                return msg;
            }
            saved.push_back(std::move(msg));
        }
        return nlohmann::json{{"status", "timeout"}};
    }

    nlohmann::json waitForEvent(const std::string& eventName, int maxMsgs = 16)
    {
        std::deque<nlohmann::json> saved;
        for (int i = 0; i < maxMsgs; ++i) {
            nlohmann::json msg = readNext();
            if (msg.value("event", "") == eventName) {
                std::scoped_lock lock(m_mutex);
                for (auto& item : saved) {
                    m_pending.push_back(std::move(item));
                }
                return msg;
            }
            saved.push_back(std::move(msg));
        }
        return nlohmann::json::object();
    }

private:
    void handleMessage(const ix::WebSocketMessage& msg)
    {
        switch (msg.type) {
            case ix::WebSocketMessageType::Open: {
                std::scoped_lock lock(m_mutex);
                m_opened = true;
                m_cv.notify_all();
                break;
            }
            case ix::WebSocketMessageType::Message: {
                if (msg.binary) {
                    break;
                }
                nlohmann::json parsed = nlohmann::json::parse(msg.str, nullptr, false);
                if (parsed.is_discarded()) {
                    break;
                }
                {
                    std::scoped_lock lock(m_mutex);
                    m_incoming.push_back(std::move(parsed));
                }
                m_cv.notify_all();
                break;
            }
            case ix::WebSocketMessageType::Close: {
                {
                    std::scoped_lock lock(m_mutex);
                    m_closed = true;
                    if (m_error.empty()) {
                        m_error = msg.closeInfo.reason;
                    }
                }
                m_cv.notify_all();
                break;
            }
            case ix::WebSocketMessageType::Error: {
                {
                    std::scoped_lock lock(m_mutex);
                    m_closed = true;
                    m_error = msg.errorInfo.reason;
                }
                m_cv.notify_all();
                break;
            }
            default:
                break;
        }
    }

    ix::WebSocket m_ws;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<nlohmann::json> m_incoming;
    std::deque<nlohmann::json> m_pending;
    bool m_opened = false;
    bool m_closed = false;
    std::string m_error;
    std::atomic<bool> m_closeRequested{false};
};

} // namespace framedag_test

#endif // FRAMEDAG_TEST_NET_H_

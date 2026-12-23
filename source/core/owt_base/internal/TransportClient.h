// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef TransportClient_h
#define TransportClient_h

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>

#include <logger.h>

#include "IOService.h"
#include "TransportBase.h"

namespace owt_base {

class TransportClient final : public TransportSession::Listener {
    DECLARE_LOGGER();

public:
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void onConnected() = 0;
        virtual void onData(std::span<const uint8_t> data) = 0;
        virtual void onDisconnected() = 0;
    };

    explicit TransportClient(Listener* listener);
    ~TransportClient() override;

    TransportClient(const TransportClient&) = delete;
    TransportClient& operator=(const TransportClient&) = delete;
    TransportClient(TransportClient&&) = delete;
    TransportClient& operator=(TransportClient&&) = delete;

    void enableSecure();
    bool enableSecure(const std::string& caFile, bool verifyPeer = false);
    void createConnection(const std::string& ip, unsigned int port);
    void sendData(std::span<const uint8_t> data);
    void close();

    // TransportSession::Listener
    void onData(uint32_t id, TransportData data) override;
    void onClose(uint32_t id) override;

private:
    std::shared_ptr<IOService> m_service;
    std::unique_ptr<boost::asio::ssl::context> m_sslContext;
    std::shared_ptr<tcp::resolver> m_resolver;
    std::shared_ptr<TransportSession> m_session;
    std::shared_ptr<std::atomic<bool>> m_alive;
    std::mutex m_sessionMutex;
    std::mutex m_listenerMutex;
    Listener* m_listener;
    std::atomic<bool> m_isClosed{false};
    std::atomic<bool> m_enableSecure{false};
};

} // namespace owt_base

#endif /* TransportClient_h */

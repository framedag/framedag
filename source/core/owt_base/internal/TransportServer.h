// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef TransportServer_h
#define TransportServer_h

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>

#include <logger.h>

#include "IOService.h"
#include "TransportBase.h"

namespace owt_base {

class TransportServer final : public TransportSession::Listener {
    DECLARE_LOGGER();

public:
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void onSessionAdded(int id) = 0;
        virtual void onSessionData(int id, std::span<const uint8_t> data) = 0;
        virtual void onSessionRemoved(int id) = 0;
    };

    explicit TransportServer(Listener* listener);
    ~TransportServer() override;

    TransportServer(const TransportServer&) = delete;
    TransportServer& operator=(const TransportServer&) = delete;
    TransportServer(TransportServer&&) = delete;
    TransportServer& operator=(TransportServer&&) = delete;

    void enableSecure();
    bool enableSecure(const std::string& certFile, const std::string& keyFile);
    [[nodiscard]] unsigned int getListeningPort() const noexcept;
    void listenTo(unsigned int minPort, unsigned int maxPort);
    void sendSessionData(int id, std::span<const uint8_t> data);
    void closeSession(int id);
    void close();

    // TransportSession::Listener
    void onData(uint32_t id, TransportData data) override;
    void onClose(uint32_t id) override;

private:
    void startAccept();

    std::shared_ptr<IOService> m_service;
    std::unique_ptr<boost::asio::ssl::context> m_sslContext;
    tcp::acceptor m_acceptor;
    std::shared_ptr<std::atomic<bool>> m_alive;
    std::atomic<bool> m_isClosed{false};
    std::atomic<bool> m_enableSecure{false};
    std::atomic<uint32_t> m_nextSessionId{1};
    std::atomic<unsigned int> m_port{0};

    std::mutex m_sessionMutex;
    std::unordered_map<uint32_t, std::shared_ptr<TransportSession>> m_sessions;
    std::mutex m_listenerMutex;
    Listener* m_listener;
};

} // namespace owt_base

#endif /* TransportServer_h */

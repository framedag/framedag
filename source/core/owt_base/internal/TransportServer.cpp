// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "TransportServer.h"

#include <boost/system/error_code.hpp>

namespace owt_base {

DEFINE_LOGGER(TransportServer, "owt.TransportServer");

TransportServer::TransportServer(Listener* listener)
    : m_service(getIOService())
    , m_acceptor(m_service->service())
    , m_alive(std::make_shared<std::atomic<bool>>(true))
    , m_listener(listener)
{
}

TransportServer::~TransportServer()
{
    close();
}

void TransportServer::enableSecure()
{
    m_enableSecure.store(true, std::memory_order_release);
}

bool TransportServer::enableSecure(const std::string& certFile, const std::string& keyFile)
{
    try {
        auto ctx = std::make_unique<boost::asio::ssl::context>(
            boost::asio::ssl::context::tls_server);
        ctx->set_options(boost::asio::ssl::context::default_workarounds |
                         boost::asio::ssl::context::no_sslv2 |
                         boost::asio::ssl::context::no_sslv3 |
                         boost::asio::ssl::context::single_dh_use);
        ctx->use_certificate_chain_file(certFile);
        ctx->use_private_key_file(keyFile, boost::asio::ssl::context::pem);
        m_sslContext = std::move(ctx);
        m_enableSecure.store(true, std::memory_order_release);
        return true;
    } catch (const std::exception& e) {
        ELOG_ERROR("Failed to configure TLS on TransportServer: %s", e.what());
        return false;
    }
}

unsigned int TransportServer::getListeningPort() const noexcept
{
    return m_port.load(std::memory_order_acquire);
}

void TransportServer::listenTo(unsigned int minPort, unsigned int maxPort)
{
    boost::system::error_code ec;
    tcp::endpoint endpoint(tcp::v4(), 0);

    if (minPort == 0 && maxPort == 0) {
        m_acceptor.open(endpoint.protocol(), ec);
        m_acceptor.set_option(tcp::acceptor::reuse_address(true), ec);
        m_acceptor.bind(endpoint, ec);
        if (!ec) {
            m_acceptor.listen(boost::asio::socket_base::max_listen_connections, ec);
        }
    } else {
        if (maxPort < minPort) {
            maxPort = minPort;
        }
        for (unsigned int port = minPort; port <= maxPort; ++port) {
            endpoint.port(static_cast<unsigned short>(port));
            m_acceptor.open(endpoint.protocol(), ec);
            if (ec) {
                continue;
            }
            m_acceptor.set_option(tcp::acceptor::reuse_address(true), ec);
            m_acceptor.bind(endpoint, ec);
            if (!ec) {
                m_acceptor.listen(boost::asio::socket_base::max_listen_connections, ec);
                if (!ec) {
                    break;
                }
            }
            boost::system::error_code closeEc;
            m_acceptor.close(closeEc);
        }
    }

    if (ec) {
        ELOG_ERROR("TransportServer failed to listen: %s", ec.message().c_str());
        return;
    }

    m_port.store(m_acceptor.local_endpoint(ec).port(), std::memory_order_release);
    ELOG_INFO("TransportServer listening on port %u (tls=%d)",
              m_port.load(std::memory_order_acquire), m_sslContext ? 1 : 0);
    startAccept();
}

void TransportServer::startAccept()
{
    if (!m_alive->load(std::memory_order_acquire) || m_isClosed.load(std::memory_order_acquire)) {
        return;
    }
    auto alive = m_alive;
    auto socket = std::make_shared<tcp::socket>(m_service->service());
    m_acceptor.async_accept(*socket, [this, alive, socket](const boost::system::error_code& ec) {
        if (!alive->load(std::memory_order_acquire) || ec ||
            m_isClosed.load(std::memory_order_acquire)) {
            return;
        }
        boost::system::error_code optEc;
        socket->set_option(tcp::no_delay(true), optEc);

        if (m_enableSecure.load(std::memory_order_acquire) && m_sslContext) {
            auto sslSocket = std::make_shared<TransportSession::SSLSocket>(
                std::move(*socket), *m_sslContext);
            sslSocket->async_handshake(
                boost::asio::ssl::stream_base::server,
                [this, alive, sslSocket](const boost::system::error_code& hsEc) {
                    if (!alive->load(std::memory_order_acquire) || hsEc ||
                        m_isClosed.load(std::memory_order_acquire)) {
                        if (hsEc && alive->load(std::memory_order_acquire)) {
                            ELOG_WARN("TransportServer TLS handshake failed: %s",
                                      hsEc.message().c_str());
                        }
                        return;
                    }
                    const uint32_t id = m_nextSessionId.fetch_add(1, std::memory_order_relaxed);
                    auto session = std::make_shared<TransportSession>(
                        id, m_service, sslSocket, this);
                    {
                        std::lock_guard<std::mutex> lock(m_sessionMutex);
                        if (m_isClosed.load(std::memory_order_acquire)) {
                            return;
                        }
                        m_sessions.emplace(id, session);
                    }
                    {
                        std::lock_guard<std::mutex> lock(m_listenerMutex);
                        if (m_listener) {
                            m_listener->onSessionAdded(static_cast<int>(id));
                        }
                    }
                    session->start();
                });
            startAccept();
            return;
        }

        const uint32_t id = m_nextSessionId.fetch_add(1, std::memory_order_relaxed);
        auto session = std::make_shared<TransportSession>(id, m_service, std::move(*socket), this);
        {
            std::lock_guard<std::mutex> lock(m_sessionMutex);
            if (m_isClosed.load(std::memory_order_acquire)) {
                return;
            }
            m_sessions.emplace(id, session);
        }
        {
            std::lock_guard<std::mutex> lock(m_listenerMutex);
            if (m_listener) {
                m_listener->onSessionAdded(static_cast<int>(id));
            }
        }
        session->start();
        startAccept();
    });
}

void TransportServer::sendSessionData(int id, const uint8_t* data, uint32_t len)
{
    std::shared_ptr<TransportSession> session;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        auto it = m_sessions.find(static_cast<uint32_t>(id));
        if (it != m_sessions.end()) {
            session = it->second;
        }
    }
    if (session) {
        session->sendData(TransportData(data, len));
    }
}

void TransportServer::closeSession(int id)
{
    std::shared_ptr<TransportSession> session;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        auto it = m_sessions.find(static_cast<uint32_t>(id));
        if (it != m_sessions.end()) {
            session = it->second;
            m_sessions.erase(it);
        }
    }
    if (session) {
        session->close();
    }
}

void TransportServer::close()
{
    bool expected = false;
    if (!m_isClosed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    m_alive->store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_listenerMutex);
        m_listener = nullptr;
    }
    if (m_service) {
        m_service->sync([this]() {
            boost::system::error_code ec;
            if (m_acceptor.is_open()) {
                m_acceptor.cancel(ec);
                m_acceptor.close(ec);
            }
        });
    }
    std::unordered_map<uint32_t, std::shared_ptr<TransportSession>> sessions;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        sessions.swap(m_sessions);
    }
    for (auto& [id, session] : sessions) {
        (void)id;
        session->close();
    }
}

void TransportServer::onData(uint32_t id, TransportData data)
{
    if (!m_alive->load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    if (m_listener) {
        m_listener->onSessionData(static_cast<int>(id), data.buffer.get(), data.length);
    }
}

void TransportServer::onClose(uint32_t id)
{
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        m_sessions.erase(id);
    }
    if (!m_alive->load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    if (m_listener) {
        m_listener->onSessionRemoved(static_cast<int>(id));
    }
}

} // namespace owt_base

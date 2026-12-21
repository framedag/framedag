// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "TransportClient.h"

#include <boost/asio/connect.hpp>

namespace owt_base {

DEFINE_LOGGER(TransportClient, "owt.TransportClient");

TransportClient::TransportClient(Listener* listener)
    : m_service(getIOService())
    , m_resolver(std::make_shared<tcp::resolver>(m_service->service()))
    , m_listener(listener)
{
}

TransportClient::~TransportClient()
{
    close();
}

void TransportClient::enableSecure()
{
    enableSecure("", false);
}

bool TransportClient::enableSecure(const std::string& caFile, bool verifyPeer)
{
    try {
        auto ctx = std::make_unique<boost::asio::ssl::context>(
            boost::asio::ssl::context::tls_client);
        if (!caFile.empty()) {
            ctx->load_verify_file(caFile);
            ctx->set_verify_mode(verifyPeer
                                     ? boost::asio::ssl::verify_peer
                                     : boost::asio::ssl::verify_none);
        } else {
            ctx->set_verify_mode(verifyPeer
                                     ? boost::asio::ssl::verify_peer
                                     : boost::asio::ssl::verify_none);
        }
        m_sslContext = std::move(ctx);
        m_enableSecure.store(true, std::memory_order_release);
        return true;
    } catch (const std::exception& e) {
        ELOG_ERROR("Failed to configure TLS on TransportClient: %s", e.what());
        return false;
    }
}

void TransportClient::createConnection(const std::string& ip, unsigned int port)
{
    if (m_isClosed.load(std::memory_order_acquire)) {
        return;
    }
    const std::string portStr = std::to_string(port);
    m_resolver->async_resolve(
        ip, portStr,
        [this](const boost::system::error_code& ec, tcp::resolver::results_type results) {
            if (ec || m_isClosed.load(std::memory_order_acquire)) {
                if (ec) {
                    ELOG_ERROR("Resolve failed: %s", ec.message().c_str());
                }
                return;
            }
            auto socket = std::make_shared<tcp::socket>(m_service->service());
            boost::asio::async_connect(
                *socket, results,
                [this, socket](const boost::system::error_code& connEc, const tcp::endpoint&) {
                    if (connEc || m_isClosed.load(std::memory_order_acquire)) {
                        if (connEc) {
                            ELOG_ERROR("Connect failed: %s", connEc.message().c_str());
                        }
                        return;
                    }
                    boost::system::error_code optEc;
                    socket->set_option(tcp::no_delay(true), optEc);

                    if (m_enableSecure.load(std::memory_order_acquire) && m_sslContext) {
                        auto sslSocket = std::make_shared<TransportSession::SSLSocket>(
                            std::move(*socket), *m_sslContext);
                        sslSocket->async_handshake(
                            boost::asio::ssl::stream_base::client,
                            [this, sslSocket](const boost::system::error_code& hsEc) {
                                if (hsEc || m_isClosed.load(std::memory_order_acquire)) {
                                    if (hsEc) {
                                        ELOG_ERROR("TransportClient TLS handshake failed: %s",
                                                   hsEc.message().c_str());
                                    }
                                    return;
                                }
                                auto session = std::make_shared<TransportSession>(
                                    1, m_service, sslSocket, this);
                                {
                                    std::lock_guard<std::mutex> lock(m_sessionMutex);
                                    m_session = session;
                                }
                                session->start();
                                std::lock_guard<std::mutex> lock(m_listenerMutex);
                                if (m_listener) {
                                    m_listener->onConnected();
                                }
                            });
                        return;
                    }

                    auto session = std::make_shared<TransportSession>(
                        1, m_service, std::move(*socket), this);
                    {
                        std::lock_guard<std::mutex> lock(m_sessionMutex);
                        m_session = session;
                    }
                    session->start();
                    std::lock_guard<std::mutex> lock(m_listenerMutex);
                    if (m_listener) {
                        m_listener->onConnected();
                    }
                });
        });
}

void TransportClient::sendData(const uint8_t* data, uint32_t len)
{
    std::shared_ptr<TransportSession> session;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        session = m_session;
    }
    if (session) {
        session->sendData(TransportData(data, len));
    }
}

void TransportClient::close()
{
    bool expected = false;
    if (!m_isClosed.compare_exchange_strong(expected, true)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_listenerMutex);
        m_listener = nullptr;
    }
    if (m_resolver) {
        m_resolver->cancel();
    }
    std::shared_ptr<TransportSession> session;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        session.swap(m_session);
    }
    if (session) {
        session->close();
    }
}

void TransportClient::onData(uint32_t /*id*/, TransportData data)
{
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    if (m_listener) {
        m_listener->onData(data.buffer.get(), data.length);
    }
}

void TransportClient::onClose(uint32_t /*id*/)
{
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        m_session.reset();
    }
    std::lock_guard<std::mutex> lock(m_listenerMutex);
    if (m_listener) {
        m_listener->onDisconnected();
    }
}

} /* namespace owt_base */

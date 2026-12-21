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
    m_enableSecure.store(true, std::memory_order_release);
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

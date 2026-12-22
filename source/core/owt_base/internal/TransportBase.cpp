// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "TransportBase.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cstring>

#include <boost/asio/buffer.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>

namespace owt_base {

DEFINE_LOGGER(TransportSession, "owt.TransportSession");

namespace {

constexpr uint32_t kHeaderSize = 4;
constexpr uint32_t kInitialReadBufSize = 4096;
constexpr uint32_t kMaxMessageSize = 16u * 1024u * 1024u;

struct SecretState {
    std::mutex mutex;
    std::string passphrase;
};

SecretState& secretState()
{
    static SecretState state;
    return state;
}

} // namespace

TransportMessage::TransportMessage()
    : m_buffer(std::make_shared<uint8_t[]>(kHeaderSize))
    , m_bufferSize(kHeaderSize)
{
}

TransportMessage::TransportMessage(const uint8_t* data, uint32_t length)
    : m_buffer(std::make_shared<uint8_t[]>(kHeaderSize + length))
    , m_bufferSize(kHeaderSize + length)
    , m_receivedBytes(kHeaderSize + length)
{
    const uint32_t netLen = htonl(length);
    std::memcpy(m_buffer.get(), &netLen, kHeaderSize);
    if (data && length > 0) {
        std::memcpy(m_buffer.get() + kHeaderSize, data, length);
    }
}

bool TransportMessage::isComplete() const noexcept
{
    return m_receivedBytes >= kHeaderSize && missingBytes() == 0;
}

uint32_t TransportMessage::missingBytes() const noexcept
{
    if (m_receivedBytes < kHeaderSize) {
        return kHeaderSize - m_receivedBytes;
    }
    const uint32_t expected = payloadLength() + kHeaderSize;
    return expected > m_receivedBytes ? (expected - m_receivedBytes) : 0;
}

TransportMessage::FillStatus TransportMessage::fillData(const uint8_t* data,
                                                        uint32_t length,
                                                        uint32_t& consumed)
{
    consumed = 0;
    if (!data || length == 0) {
        return FillStatus::Ok;
    }
    if (m_receivedBytes < kHeaderSize) {
        const uint32_t headerNeed = kHeaderSize - m_receivedBytes;
        const uint32_t copyLen = std::min(headerNeed, length);
        std::memcpy(m_buffer.get() + m_receivedBytes, data, copyLen);
        m_receivedBytes += copyLen;
        consumed += copyLen;
        if (m_receivedBytes == kHeaderSize) {
            const uint32_t pLen = payloadLength();
            if (pLen > kMaxMessageSize) {
                clear();
                return FillStatus::OversizedError;
            }
            const uint32_t totalSize = kHeaderSize + pLen;
            if (totalSize > m_bufferSize) {
                auto newBuf = std::make_shared<uint8_t[]>(totalSize);
                std::memcpy(newBuf.get(), m_buffer.get(), kHeaderSize);
                m_buffer = std::move(newBuf);
                m_bufferSize = totalSize;
            }
        }
    }
    if (m_receivedBytes >= kHeaderSize && consumed < length) {
        const uint32_t need = missingBytes();
        const uint32_t copyLen = std::min(need, length - consumed);
        if (copyLen > 0) {
            std::memcpy(m_buffer.get() + m_receivedBytes, data + consumed, copyLen);
            m_receivedBytes += copyLen;
            consumed += copyLen;
        }
    }
    return FillStatus::Ok;
}

void TransportMessage::clear()
{
    m_receivedBytes = 0;
    if (m_bufferSize < kHeaderSize) {
        m_buffer = std::make_shared<uint8_t[]>(kHeaderSize);
        m_bufferSize = kHeaderSize;
    }
}

uint8_t* TransportMessage::payloadData() const noexcept
{
    return m_buffer.get() + kHeaderSize;
}

uint32_t TransportMessage::payloadLength() const noexcept
{
    if (m_receivedBytes < kHeaderSize) {
        return 0;
    }
    uint32_t netLen = 0;
    std::memcpy(&netLen, m_buffer.get(), kHeaderSize);
    return ntohl(netLen);
}

uint8_t* TransportMessage::messageData() const noexcept
{
    return m_buffer.get();
}

uint32_t TransportMessage::messageLength() const noexcept
{
    return kHeaderSize + payloadLength();
}

TransportData::TransportData(const uint8_t* data, uint32_t len)
    : buffer(len > 0 ? std::make_shared<uint8_t[]>(len) : nullptr)
    , length(len)
{
    if (data && len > 0) {
        std::memcpy(buffer.get(), data, len);
    }
}

TransportData TransportData::makeFramed(const uint8_t* data, uint32_t len)
{
    TransportData framed;
    framed.length = kHeaderSize + len;
    framed.buffer = std::make_shared<uint8_t[]>(framed.length);
    const uint32_t netLen = htonl(len);
    std::memcpy(framed.buffer.get(), &netLen, kHeaderSize);
    if (data && len > 0) {
        std::memcpy(framed.buffer.get() + kHeaderSize, data, len);
    }
    return framed;
}

TransportSession::TransportSession(uint32_t id,
                                   std::shared_ptr<IOService> service,
                                   tcp::socket socket,
                                   Listener* listener)
    : m_id(id)
    , m_service(std::move(service))
    , m_socket(std::move(socket))
    , m_receivedBuffer(kInitialReadBufSize)
    , m_listener(listener)
{
}

TransportSession::TransportSession(uint32_t id,
                                   std::shared_ptr<IOService> service,
                                   std::shared_ptr<SSLSocket> sslSocket,
                                   Listener* listener)
    : m_id(id)
    , m_service(std::move(service))
    , m_socket(m_service->service())
    , m_sslSocket(std::move(sslSocket))
    , m_receivedBuffer(kInitialReadBufSize)
    , m_listener(listener)
{
}

TransportSession::~TransportSession() = default;

void TransportSession::start()
{
    auto self = shared_from_this();
    boost::asio::post(m_service->service(), [self]() {
        self->receiveData();
    });
}

void TransportSession::close()
{
    {
        std::lock_guard<std::mutex> lock(m_listenerMutex);
        m_listener = nullptr;
    }
    auto self = shared_from_this();
    boost::asio::post(m_service->service(), [self]() {
        self->handleClose();
    });
}

void TransportSession::handleClose()
{
    if (m_isClosed) {
        return;
    }
    m_isClosed = true;
    boost::system::error_code ec;
    if (m_sslSocket) {
        m_sslSocket->lowest_layer().shutdown(tcp::socket::shutdown_both, ec);
        m_sslSocket->lowest_layer().close(ec);
    } else if (m_socket.is_open()) {
        m_socket.shutdown(tcp::socket::shutdown_both, ec);
        m_socket.close(ec);
    }
    while (!m_sendQueue.empty()) {
        m_sendQueue.pop();
    }
    m_queuedBytes = 0;

    Listener* listener = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_listenerMutex);
        listener = m_listener;
        m_listener = nullptr;
    }
    if (listener) {
        listener->onClose(m_id);
    }
}

void TransportSession::sendData(TransportData data)
{
    if (data.length > kMaxMessageSize) {
        ELOG_WARN("Dropping oversized outbound transport frame (%u bytes)", data.length);
        return;
    }
    // Frame once into a single buffer (avoids double allocation/memcpy).
    TransportData framed = TransportData::makeFramed(data.buffer.get(), data.length);
    auto self = shared_from_this();
    boost::asio::post(m_service->service(), [self, framed = std::move(framed)]() mutable {
        self->prepareSend(std::move(framed));
    });
}

void TransportSession::prepareSend(TransportData framed)
{
    if (m_isClosed) {
        return;
    }
    // Backpressure: drop oldest queued frames if the peer stalls (never drop the in-flight front).
    while (m_sendQueue.size() > (m_sending ? 1u : 0u) &&
           (m_sendQueue.size() >= kMaxQueuedMessages ||
            m_queuedBytes + framed.length > kMaxQueuedBytes)) {
        if (m_sending) {
            // Keep index 0 alive because async_write holds a raw pointer to front.buffer.
            TransportData inFlight = std::move(m_sendQueue.front());
            m_sendQueue.pop();
            m_queuedBytes -= m_sendQueue.front().length;
            m_sendQueue.pop();
            std::queue<TransportData> rebuilt;
            rebuilt.push(std::move(inFlight));
            while (!m_sendQueue.empty()) {
                rebuilt.push(std::move(m_sendQueue.front()));
                m_sendQueue.pop();
            }
            m_sendQueue.swap(rebuilt);
        } else {
            m_queuedBytes -= m_sendQueue.front().length;
            m_sendQueue.pop();
        }
    }
    m_queuedBytes += framed.length;
    m_sendQueue.push(std::move(framed));
    if (!m_sending) {
        sendHandler();
    }
}

void TransportSession::sendHandler()
{
    if (m_isClosed || m_sendQueue.empty()) {
        m_sending = false;
        return;
    }
    m_sending = true;
    auto& front = m_sendQueue.front();
    auto self = shared_from_this();
    auto buf = boost::asio::buffer(front.buffer.get(), front.length);
    if (m_sslSocket) {
        boost::asio::async_write(*m_sslSocket, buf,
            [self](const boost::system::error_code& ec, std::size_t bytes) {
                self->writeHandler(ec, bytes);
            });
    } else {
        boost::asio::async_write(m_socket, buf,
            [self](const boost::system::error_code& ec, std::size_t bytes) {
                self->writeHandler(ec, bytes);
            });
    }
}

void TransportSession::writeHandler(const boost::system::error_code& ec, std::size_t /*bytes*/)
{
    if (ec) {
        handleClose();
        return;
    }
    if (!m_sendQueue.empty()) {
        m_queuedBytes -= m_sendQueue.front().length;
        m_sendQueue.pop();
    }
    sendHandler();
}

void TransportSession::receiveData()
{
    if (m_isClosed) {
        return;
    }
    auto self = shared_from_this();
    const uint32_t need = std::min<uint32_t>(
        m_receivedMessage.missingBytes(),
        static_cast<uint32_t>(m_receivedBuffer.size()));
    auto buf = boost::asio::buffer(m_receivedBuffer.data(), need);
    if (m_sslSocket) {
        boost::asio::async_read(*m_sslSocket, buf,
            [self](const boost::system::error_code& ec, std::size_t bytes) {
                self->readHandler(ec, bytes);
            });
    } else {
        boost::asio::async_read(m_socket, buf,
            [self](const boost::system::error_code& ec, std::size_t bytes) {
                self->readHandler(ec, bytes);
            });
    }
}

void TransportSession::readHandler(const boost::system::error_code& ec, std::size_t bytes)
{
    if (ec || m_isClosed) {
        handleClose();
        return;
    }
    uint32_t offset = 0;
    const auto total = static_cast<uint32_t>(bytes);
    while (offset < total) {
        uint32_t consumed = 0;
        const auto status = m_receivedMessage.fillData(
            m_receivedBuffer.data() + offset, total - offset, consumed);
        if (status == TransportMessage::FillStatus::OversizedError) {
            ELOG_WARN("Closing session %u due to oversized transport message (>%u bytes)",
                      m_id, kMaxMessageSize);
            handleClose();
            return;
        }
        offset += consumed;
        if (m_receivedMessage.isComplete()) {
            TransportData payload(m_receivedMessage.payloadData(), m_receivedMessage.payloadLength());
            m_receivedMessage.clear();
            Listener* listener = nullptr;
            {
                std::lock_guard<std::mutex> lock(m_listenerMutex);
                listener = m_listener;
            }
            if (listener) {
                listener->onData(m_id, std::move(payload));
            }
        }
    }
    receiveData();
}

void TransportSecret::setPassphrase(std::string p)
{
    auto& state = secretState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.passphrase = std::move(p);
}

std::string TransportSecret::getPassphrase()
{
    auto& state = secretState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.passphrase;
}

} // namespace owt_base

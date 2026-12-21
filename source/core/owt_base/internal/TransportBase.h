// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef TransportBase_h
#define TransportBase_h

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <vector>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/system/error_code.hpp>

#include <logger.h>

#include "IOService.h"

namespace owt_base {

constexpr uint8_t TDT_FEEDBACK_MSG = 0x5A;
constexpr uint8_t TDT_MEDIA_FRAME = 0x8F;
constexpr uint8_t TDT_MEDIA_METADATA = 0x3A;

using boost::asio::ip::tcp;

/*
 * TransportMessage wire format:
 * | 4 bytes big-endian payload length | payload length bytes |
 */
class TransportMessage {
public:
    TransportMessage();
    TransportMessage(const uint8_t* data, uint32_t length);

    bool isComplete() const;
    uint32_t missingBytes() const;
    uint32_t fillData(const uint8_t* data, uint32_t length);
    void clear();

    uint8_t* payloadData() const;
    uint32_t payloadLength() const;
    uint8_t* messageData() const;
    uint32_t messageLength() const;

private:
    std::shared_ptr<uint8_t[]> m_buffer;
    uint32_t m_bufferSize = 0;
    uint32_t m_receivedBytes = 0;
};

struct TransportData {
    TransportData() = default;
    TransportData(const uint8_t* data, uint32_t len);
    std::shared_ptr<uint8_t[]> buffer;
    uint32_t length = 0;
};

class TransportSession : public std::enable_shared_from_this<TransportSession> {
    DECLARE_LOGGER();

public:
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void onData(uint32_t id, TransportData data) = 0;
        virtual void onClose(uint32_t id) = 0;
    };

    using SSLSocket = boost::asio::ssl::stream<tcp::socket>;

    TransportSession(uint32_t id,
                     std::shared_ptr<IOService> service,
                     tcp::socket socket,
                     Listener* listener);
    TransportSession(uint32_t id,
                     std::shared_ptr<IOService> service,
                     std::shared_ptr<SSLSocket> sslSocket,
                     Listener* listener);
    virtual ~TransportSession();

    void sendData(TransportData data);
    void start();
    void close();

private:
    void receiveData();
    void readHandler(const boost::system::error_code& ec, std::size_t bytes);
    void prepareSend(TransportData data);
    void sendHandler();
    void writeHandler(const boost::system::error_code& ec, std::size_t bytes);
    void handleClose();

    uint32_t m_id;
    std::shared_ptr<IOService> m_service;
    tcp::socket m_socket;
    std::shared_ptr<SSLSocket> m_sslSocket;
    TransportMessage m_receivedMessage;
    std::vector<uint8_t> m_receivedBuffer;
    std::queue<TransportData> m_sendQueue;
    bool m_isClosed = false;
    bool m_sending = false;
    std::mutex m_listenerMutex;
    Listener* m_listener;
};

class TransportSecret {
public:
    static void setPassphrase(std::string p);
    static std::string getPassphrase();
};

} /* namespace owt_base */

#endif /* TransportBase_h */

// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef TransportBase_h
#define TransportBase_h

#include <atomic>
#include <cstddef>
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

inline constexpr uint8_t TDT_FEEDBACK_MSG = 0x5A;
inline constexpr uint8_t TDT_MEDIA_FRAME = 0x8F;
inline constexpr uint8_t TDT_MEDIA_METADATA = 0x3A;

using boost::asio::ip::tcp;

/*
 * TransportMessage wire format:
 * | 4 bytes big-endian payload length | payload length bytes |
 */
class TransportMessage final {
public:
    enum class FillStatus {
        Ok,
        OversizedError,
    };

    TransportMessage();
    TransportMessage(const uint8_t* data, uint32_t length);

    [[nodiscard]] bool isComplete() const noexcept;
    [[nodiscard]] uint32_t missingBytes() const noexcept;
    [[nodiscard]] FillStatus fillData(const uint8_t* data, uint32_t length, uint32_t& consumed);
    void clear();

    [[nodiscard]] uint8_t* payloadData() const noexcept;
    [[nodiscard]] uint32_t payloadLength() const noexcept;
    [[nodiscard]] uint8_t* messageData() const noexcept;
    [[nodiscard]] uint32_t messageLength() const noexcept;

private:
    std::shared_ptr<uint8_t[]> m_buffer;
    uint32_t m_bufferSize = 0;
    uint32_t m_receivedBytes = 0;
};

struct TransportData {
    TransportData() = default;
    TransportData(const uint8_t* data, uint32_t len);
    [[nodiscard]] static TransportData makeFramed(const uint8_t* data, uint32_t len);

    std::shared_ptr<uint8_t[]> buffer;
    uint32_t length = 0;
};

class TransportSession final : public std::enable_shared_from_this<TransportSession> {
    DECLARE_LOGGER();

public:
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void onData(uint32_t id, TransportData data) = 0;
        virtual void onClose(uint32_t id) = 0;
    };

    using SSLSocket = boost::asio::ssl::stream<tcp::socket>;

    static constexpr size_t kMaxQueuedMessages = 512;
    static constexpr size_t kMaxQueuedBytes = 8u * 1024u * 1024u;

    TransportSession(uint32_t id,
                     std::shared_ptr<IOService> service,
                     tcp::socket socket,
                     Listener* listener);
    TransportSession(uint32_t id,
                     std::shared_ptr<IOService> service,
                     std::shared_ptr<SSLSocket> sslSocket,
                     Listener* listener);
    ~TransportSession();

    TransportSession(const TransportSession&) = delete;
    TransportSession& operator=(const TransportSession&) = delete;
    TransportSession(TransportSession&&) = delete;
    TransportSession& operator=(TransportSession&&) = delete;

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
    size_t m_queuedBytes = 0;
    bool m_isClosed = false;
    bool m_sending = false;
    std::mutex m_listenerMutex;
    Listener* m_listener;
};

class TransportSecret final {
public:
    static void setPassphrase(std::string p);
    [[nodiscard]] static std::string getPassphrase();
};

} // namespace owt_base

#endif /* TransportBase_h */

// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "InternalClient.h"

#include <array>
#include <cstring>

namespace framedag_base {

DEFINE_LOGGER(InternalClient, "framedag.InternalClient");

InternalClient::InternalClient(const std::string& streamId,
                               const std::string& /*protocol*/,
                               Listener* listener)
    : m_client(std::make_shared<TransportClient>(this))
    , m_streamId(streamId)
    , m_listener(listener)
{
}

InternalClient::InternalClient(const std::string& streamId,
                               const std::string& protocol,
                               const std::string& ip,
                               unsigned int port,
                               Listener* listener)
    : InternalClient(streamId, protocol, listener)
{
    if (!TransportSecret::getPassphrase().empty()) {
        m_client->enableSecure();
    }
    m_client->createConnection(ip, port);
}

InternalClient::InternalClient(const std::string& streamId,
                               const std::string& protocol,
                               const std::string& ip,
                               unsigned int port,
                               Listener* listener,
                               bool useTls,
                               const std::string& tlsCaFile)
    : InternalClient(streamId, protocol, listener)
{
    if (useTls) {
        m_client->enableSecure(tlsCaFile, !tlsCaFile.empty());
    }
    m_client->createConnection(ip, port);
}

InternalClient::~InternalClient()
{
    m_ready.store(false, std::memory_order_release);
    {
        std::scoped_lock lock(m_listenerMutex);
        m_listener = nullptr;
    }
    if (m_client) {
        m_client->close();
        m_client.reset();
    }
}

void InternalClient::connect(const std::string& ip, unsigned int port)
{
    if (m_client) {
        m_client->createConnection(ip, port);
    }
}

void InternalClient::onFeedback(const FeedbackMsg& msg)
{
    if (!m_ready.load(std::memory_order_acquire) && msg.cmd != INIT_STREAM_ID) {
        return;
    }
    if (!m_client) {
        return;
    }
    std::array<uint8_t, 1 + sizeof(FeedbackMsg)> sendBuffer{};
    sendBuffer[0] = TDT_FEEDBACK_MSG;
    std::memcpy(sendBuffer.data() + 1, &msg, sizeof(FeedbackMsg));
    m_client->sendData(sendBuffer);
}

void InternalClient::onConnected()
{
    if (!m_streamId.empty()) {
        FeedbackMsg msg(VIDEO_FEEDBACK, INIT_STREAM_ID);
        if (m_streamId.length() > FeedbackMsg::kMaxBufferByteLength) {
            ELOG_WARN("Too long streamId:%s, will be resized", m_streamId.c_str());
            m_streamId.resize(FeedbackMsg::kMaxBufferByteLength);
        }
        std::memcpy(msg.buffer.data, m_streamId.data(), m_streamId.length());
        msg.buffer.len = static_cast<uint32_t>(m_streamId.length());
        onFeedback(msg);
    }
    m_ready.store(true, std::memory_order_release);

    Listener* listener = nullptr;
    {
        std::scoped_lock lock(m_listenerMutex);
        listener = m_listener;
    }
    if (listener) {
        listener->onConnected();
    }
}

void InternalClient::onData(std::span<const uint8_t> bytes)
{
    if (bytes.size() <= 1) {
        return;
    }
    switch (bytes[0]) {
        case TDT_MEDIA_FRAME: {
            if (bytes.size() < 1 + sizeof(Frame)) {
                return;
            }
            Frame frame{};
            std::memcpy(&frame, bytes.data() + 1, sizeof(Frame));
            const auto payload = bytes.subspan(1 + sizeof(Frame));
            if (frame.length > payload.size()) {
                return;
            }
            frame.payload = payload.empty() ? nullptr : const_cast<uint8_t*>(payload.data());
            deliverFrame(frame);
            break;
        }
        case TDT_MEDIA_METADATA: {
            if (bytes.size() < 1 + sizeof(MetaData)) {
                return;
            }
            MetaData metadata{};
            std::memcpy(&metadata, bytes.data() + 1, sizeof(MetaData));
            const auto payload = bytes.subspan(1 + sizeof(MetaData));
            if (metadata.length > payload.size()) {
                return;
            }
            metadata.payload = payload.empty() ? nullptr : const_cast<uint8_t*>(payload.data());
            deliverMetaData(metadata);
            break;
        }
        default:
            break;
    }
}

void InternalClient::onDisconnected()
{
    m_ready.store(false, std::memory_order_release);
    Listener* listener = nullptr;
    {
        std::scoped_lock lock(m_listenerMutex);
        listener = m_listener;
    }
    if (listener) {
        listener->onDisconnected();
    }
}

} // namespace framedag_base

// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "InternalServer.h"

#include <cassert>
#include <cstring>
#include <vector>

namespace owt_base {

DEFINE_LOGGER(InternalServer, "owt.InternalServer");

InternalServer::InternalServer(const std::string& /*protocol*/,
                               unsigned int minPort,
                               unsigned int maxPort,
                               Listener* listener)
    : m_server(std::make_shared<TransportServer>(this))
    , m_listener(listener)
{
    if (!TransportSecret::getPassphrase().empty()) {
        m_server->enableSecure();
    }
    m_server->listenTo(minPort, maxPort);
}

InternalServer::InternalServer(const std::string& /*protocol*/,
                               unsigned int minPort,
                               unsigned int maxPort,
                               Listener* listener,
                               const std::string& tlsCertFile,
                               const std::string& tlsKeyFile)
    : m_server(std::make_shared<TransportServer>(this))
    , m_listener(listener)
{
    if (!tlsCertFile.empty() && !tlsKeyFile.empty()) {
        m_server->enableSecure(tlsCertFile, tlsKeyFile);
    }
    m_server->listenTo(minPort, maxPort);
}

InternalServer::~InternalServer()
{
    std::vector<std::pair<FrameSource*, std::shared_ptr<InternalSession>>> toDetach;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        m_listener = nullptr;
        for (const auto& [streamId, ids] : m_sessionIdMap) {
            auto srcIt = m_sourceMap.find(streamId);
            if (srcIt == m_sourceMap.end()) {
                continue;
            }
            for (int sid : ids) {
                auto sessIt = m_sessions.find(sid);
                if (sessIt != m_sessions.end()) {
                    toDetach.emplace_back(srcIt->second, sessIt->second);
                }
            }
        }
        m_sessions.clear();
        m_sessionIdMap.clear();
        m_sourceMap.clear();
    }
    for (auto& [src, sess] : toDetach) {
        if (src) {
            src->removeAudioDestination(sess.get());
            src->removeVideoDestination(sess.get());
            src->removeDataDestination(sess.get());
        }
    }
    m_server->close();
}

bool InternalServer::addSource(const std::string& streamId, FrameSource* src)
{
    if (!src) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_sessionMutex);
    if (m_sourceMap.count(streamId)) {
        ELOG_WARN("Source for stream:%s already added", streamId.c_str());
        return false;
    }
    m_sourceMap[streamId] = src;
    return true;
}

bool InternalServer::removeSource(const std::string& streamId)
{
    FrameSource* src = nullptr;
    std::vector<int> sessionIds;
    std::vector<std::shared_ptr<InternalSession>> removedSessions;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        auto it = m_sourceMap.find(streamId);
        if (it == m_sourceMap.end()) {
            ELOG_WARN("Invalid source for stream:%s to remove", streamId.c_str());
            return false;
        }
        src = it->second;
        m_sourceMap.erase(it);

        auto idIt = m_sessionIdMap.find(streamId);
        if (idIt != m_sessionIdMap.end()) {
            for (int sId : idIt->second) {
                sessionIds.push_back(sId);
                auto sIt = m_sessions.find(sId);
                if (sIt != m_sessions.end()) {
                    removedSessions.push_back(sIt->second);
                    m_sessions.erase(sIt);
                }
            }
            m_sessionIdMap.erase(idIt);
        }
    }

    if (src) {
        for (auto& sess : removedSessions) {
            src->removeAudioDestination(sess.get());
            src->removeVideoDestination(sess.get());
            src->removeDataDestination(sess.get());
        }
    }
    for (int sId : sessionIds) {
        m_server->closeSession(sId);
    }
    return true;
}

unsigned int InternalServer::getListeningPort() const
{
    return m_server->getListeningPort();
}

void InternalServer::onSessionAdded(int id)
{
    std::lock_guard<std::mutex> lock(m_sessionMutex);
    if (m_sessions.count(id)) {
        ELOG_WARN("Duplicate session added:%d", id);
    } else {
        m_sessions[id] = std::make_shared<InternalSession>(id, this);
    }
}

void InternalServer::onSessionData(int id, uint8_t* data, uint32_t len)
{
    if (!data || len < 1 + sizeof(FeedbackMsg)) {
        return;
    }
    if (data[0] != TDT_FEEDBACK_MSG) {
        ELOG_WARN("Receive unexpected data tag=%u from:%d", data[0], id);
        return;
    }

    FeedbackMsg fbMsg(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
    std::memcpy(&fbMsg, data + 1, sizeof(FeedbackMsg));

    if (fbMsg.cmd == INIT_STREAM_ID) {
        const size_t safeLen = std::min<size_t>(fbMsg.buffer.len, FeedbackMsg::kMaxBufferByteLength);
        std::string streamId(fbMsg.buffer.data, safeLen);
        FrameSource* src = nullptr;
        std::shared_ptr<InternalSession> session;
        Listener* listener = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_sessionMutex);
            auto sIt = m_sessions.find(id);
            if (sIt == m_sessions.end()) {
                return;
            }
            session = sIt->second;
            if (!session->streamId().empty()) {
                return;
            }
            auto srcIt = m_sourceMap.find(streamId);
            if (srcIt == m_sourceMap.end()) {
                ELOG_WARN("Unknown streamId:%s", streamId.c_str());
                return;
            }
            src = srcIt->second;
            session->setStreamId(streamId);
            m_sessionIdMap[streamId].insert(id);
            listener = m_listener;
        }
        if (src) {
            src->addAudioDestination(session.get());
            src->addVideoDestination(session.get());
            src->addDataDestination(session.get());
        }
        if (listener) {
            listener->onConnected(streamId);
        }
    } else {
        FrameSource* src = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_sessionMutex);
            auto sIt = m_sessions.find(id);
            if (sIt == m_sessions.end()) {
                return;
            }
            const std::string streamId = sIt->second->streamId();
            auto srcIt = m_sourceMap.find(streamId);
            if (srcIt != m_sourceMap.end()) {
                src = srcIt->second;
            }
        }
        if (src) {
            src->onFeedback(fbMsg);
        }
    }
}

void InternalServer::onSessionRemoved(int id)
{
    std::shared_ptr<InternalSession> session;
    std::string streamId;
    FrameSource* src = nullptr;
    Listener* listener = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        auto sIt = m_sessions.find(id);
        if (sIt == m_sessions.end()) {
            return;
        }
        session = sIt->second;
        streamId = session->streamId();
        m_sessions.erase(sIt);
        if (!streamId.empty()) {
            auto srcIt = m_sourceMap.find(streamId);
            if (srcIt != m_sourceMap.end()) {
                src = srcIt->second;
            }
            auto idIt = m_sessionIdMap.find(streamId);
            if (idIt != m_sessionIdMap.end()) {
                idIt->second.erase(id);
            }
        }
        listener = m_listener;
    }
    if (src) {
        src->removeAudioDestination(session.get());
        src->removeVideoDestination(session.get());
        src->removeDataDestination(session.get());
    }
    if (listener && !streamId.empty()) {
        listener->onDisconnected(streamId);
    }
}

void InternalServer::InternalSession::onFrame(const Frame& frame)
{
    std::vector<uint8_t> sendBuffer(1 + sizeof(Frame) + frame.length);
    sendBuffer[0] = TDT_MEDIA_FRAME;
    std::memcpy(sendBuffer.data() + 1, &frame, sizeof(Frame));
    if (frame.payload && frame.length > 0) {
        std::memcpy(sendBuffer.data() + 1 + sizeof(Frame), frame.payload, frame.length);
    }
    m_parent->m_server->sendSessionData(m_id, sendBuffer.data(), static_cast<uint32_t>(sendBuffer.size()));
}

void InternalServer::InternalSession::onMetaData(const MetaData& metadata)
{
    std::vector<uint8_t> sendBuffer(1 + sizeof(MetaData) + metadata.length);
    sendBuffer[0] = TDT_MEDIA_METADATA;
    std::memcpy(sendBuffer.data() + 1, &metadata, sizeof(MetaData));
    if (metadata.payload && metadata.length > 0) {
        std::memcpy(sendBuffer.data() + 1 + sizeof(MetaData), metadata.payload, metadata.length);
    }
    m_parent->m_server->sendSessionData(m_id, sendBuffer.data(), static_cast<uint32_t>(sendBuffer.size()));
}

} /* namespace owt_base */

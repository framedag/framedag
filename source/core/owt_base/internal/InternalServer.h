// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef InternalServer_h
#define InternalServer_h

#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>

#include <logger.h>

#include "MediaFramePipeline.h"
#include "TransportServer.h"

namespace owt_base {

class InternalServer : public TransportServer::Listener {
    DECLARE_LOGGER();

public:
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void onConnected(const std::string& id) = 0;
        virtual void onDisconnected(const std::string& id) = 0;
    };

    InternalServer(const std::string& protocol,
                   unsigned int minPort,
                   unsigned int maxPort,
                   Listener* listener);
    InternalServer(const std::string& protocol,
                   unsigned int minPort,
                   unsigned int maxPort,
                   Listener* listener,
                   const std::string& tlsCertFile,
                   const std::string& tlsKeyFile);
    ~InternalServer() override;

    bool addSource(const std::string& streamId, FrameSource* src);
    bool removeSource(const std::string& streamId);
    unsigned int getListeningPort() const;

    // TransportServer::Listener
    void onSessionAdded(int id) override;
    void onSessionData(int id, uint8_t* data, uint32_t len) override;
    void onSessionRemoved(int id) override;

private:
    class InternalSession final : public FrameDestination {
    public:
        InternalSession(int id, InternalServer* p)
            : m_id(id), m_parent(p) {}

        void onFrame(const Frame& frame) override;
        void onMetaData(const MetaData& metadata) override;

        int id() const { return m_id; }
        std::string streamId() const { return m_streamId; }
        void setStreamId(const std::string& streamId) { m_streamId = streamId; }

    private:
        int m_id;
        std::string m_streamId;
        InternalServer* m_parent;
    };

    std::shared_ptr<TransportServer> m_server;
    std::mutex m_sessionMutex;
    std::unordered_map<std::string, FrameSource*> m_sourceMap;
    std::unordered_map<std::string, std::set<int>> m_sessionIdMap;
    std::unordered_map<int, std::shared_ptr<InternalSession>> m_sessions;
    Listener* m_listener;
};

} /* namespace owt_base */

#endif /* InternalServer_h */

// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "CascadeBridge.h"

#include <vector>

namespace framedag_media_hub {

DEFINE_LOGGER(CascadeBridge, "framedag.CascadeBridge");

namespace {

class NoopServerListener final : public framedag_base::InternalServer::Listener {
public:
    void onConnected(const std::string&) override {}
    void onDisconnected(const std::string&) override {}
};

class NoopClientListener final : public framedag_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

NoopServerListener g_noopServerListener;
NoopClientListener g_noopClientListener;

} // namespace

CascadeBridge::CascadeBridge(std::string advertiseIp,
                             std::string tlsCertFile,
                             std::string tlsKeyFile,
                             std::string defaultTlsCaFile)
    : m_advertiseIp(advertiseIp.empty() ? "127.0.0.1" : std::move(advertiseIp))
    , m_tlsCertFile(std::move(tlsCertFile))
    , m_tlsKeyFile(std::move(tlsKeyFile))
    , m_defaultTlsCaFile(std::move(defaultTlsCaFile))
{
}

CascadeBridge::~CascadeBridge()
{
    stopAll();
}

bool CascadeBridge::ensureServerStarted()
{
    if (m_server) {
        return true;
    }
    if (!m_tlsCertFile.empty() && !m_tlsKeyFile.empty()) {
        m_server = std::make_unique<framedag_base::InternalServer>(
            "tcp", 0, 0, &g_noopServerListener, m_tlsCertFile, m_tlsKeyFile);
    } else {
        m_server = std::make_unique<framedag_base::InternalServer>(
            "tcp", 0, 0, &g_noopServerListener);
    }
    ELOG_INFO("CascadeBridge InternalServer listening on %s:%u (tls=%d)",
              m_advertiseIp.c_str(), m_server->getListeningPort(),
              (!m_tlsCertFile.empty() && !m_tlsKeyFile.empty()) ? 1 : 0);
    return m_server->getListeningPort() > 0;
}

uint16_t CascadeBridge::listeningPort()
{
    std::scoped_lock lock(m_mutex);
    if (!ensureServerStarted()) {
        return 0;
    }
    return static_cast<uint16_t>(m_server->getListeningPort());
}

bool CascadeBridge::exposeLocalSource(const std::string& mediaStreamId, framedag_base::FrameSource* source)
{
    if (!source || mediaStreamId.empty()) {
        return false;
    }
    std::scoped_lock lock(m_mutex);
    if (!ensureServerStarted()) {
        return false;
    }
    return m_server->addSource(mediaStreamId, source);
}

void CascadeBridge::unexposeLocalSource(const std::string& mediaStreamId)
{
    std::scoped_lock lock(m_mutex);
    if (m_server) {
        m_server->removeSource(mediaStreamId);
    }
}

bool CascadeBridge::startPull(const std::string& cascadeId,
                              const std::string& remoteIp,
                              uint16_t remotePort,
                              const std::string& remoteMediaStreamId,
                              const std::string& localMediaStreamId,
                              bool useTls,
                              const std::string& tlsCaFile,
                              std::string& errorOut)
{
    if (cascadeId.empty() || remoteIp.empty() || remotePort == 0 ||
        remoteMediaStreamId.empty() || localMediaStreamId.empty()) {
        errorOut = "Invalid cascade pull parameters";
        return false;
    }

    auto pull = std::make_unique<PullSession>();
    pull->cascadeId = cascadeId;
    pull->localMediaStreamId = localMediaStreamId;
    pull->relay = std::make_unique<CascadeRelay>();

    {
        std::scoped_lock lock(m_mutex);
        if (!ensureServerStarted()) {
            errorOut = "Failed to start local cascade InternalServer";
            return false;
        }
        if (m_pulls.contains(cascadeId)) {
            errorOut = "Cascade session already exists";
            return false;
        }
        m_server->addSource(localMediaStreamId, pull->relay.get());
    }

    const std::string ca = tlsCaFile.empty() ? m_defaultTlsCaFile : tlsCaFile;
    pull->client = std::make_unique<framedag_base::InternalClient>(
        remoteMediaStreamId, "tcp", remoteIp, static_cast<unsigned int>(remotePort),
        &g_noopClientListener, useTls, ca);
    pull->relay->setUpstream(pull->client.get());
    pull->client->addAudioDestination(pull->relay.get());
    pull->client->addVideoDestination(pull->relay.get());

    {
        std::scoped_lock lock(m_mutex);
        m_pulls[cascadeId] = std::move(pull);
    }

    ELOG_INFO("Cascade pull started id=%s %s:%u/%s -> %s (tls=%d)",
              cascadeId.c_str(), remoteIp.c_str(), remotePort,
              remoteMediaStreamId.c_str(), localMediaStreamId.c_str(), useTls ? 1 : 0);
    return true;
}

void CascadeBridge::stopPull(const std::string& cascadeId)
{
    std::unique_ptr<PullSession> pull;
    framedag_base::InternalServer* server = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        auto it = m_pulls.find(cascadeId);
        if (it == m_pulls.end()) {
            return;
        }
        pull = std::move(it->second);
        m_pulls.erase(it);
        server = m_server.get();
        if (server) {
            server->removeSource(pull->localMediaStreamId);
        }
    }

    if (pull->client && pull->relay) {
        pull->client->removeAudioDestination(pull->relay.get());
        pull->client->removeVideoDestination(pull->relay.get());
        pull->relay->setUpstream(nullptr);
    }
    pull->client.reset();
    pull->relay.reset();
}

void CascadeBridge::stopAll()
{
    std::vector<std::unique_ptr<PullSession>> toStop;
    {
        std::scoped_lock lock(m_mutex);
        for (auto& [id, pull] : m_pulls) {
            (void)id;
            if (m_server) {
                m_server->removeSource(pull->localMediaStreamId);
            }
            toStop.push_back(std::move(pull));
        }
        m_pulls.clear();
    }
    for (auto& pull : toStop) {
        if (pull->client && pull->relay) {
            pull->client->removeAudioDestination(pull->relay.get());
            pull->client->removeVideoDestination(pull->relay.get());
            pull->relay->setUpstream(nullptr);
        }
        pull->client.reset();
        pull->relay.reset();
    }
    std::scoped_lock lock(m_mutex);
    m_server.reset();
}

} // namespace framedag_media_hub

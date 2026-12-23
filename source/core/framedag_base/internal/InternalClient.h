// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef InternalClient_h
#define InternalClient_h

#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <string>

#include <logger.h>

#include "MediaFramePipeline.h"
#include "TransportClient.h"

namespace framedag_base {

class InternalClient final : public FrameSource,
                             public TransportClient::Listener {
    DECLARE_LOGGER();

public:
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void onConnected() = 0;
        virtual void onDisconnected() = 0;
    };

    InternalClient(const std::string& streamId,
                   const std::string& protocol,
                   Listener* listener);
    InternalClient(const std::string& streamId,
                   const std::string& protocol,
                   const std::string& ip,
                   unsigned int port,
                   Listener* listener);
    InternalClient(const std::string& streamId,
                   const std::string& protocol,
                   const std::string& ip,
                   unsigned int port,
                   Listener* listener,
                   bool useTls,
                   const std::string& tlsCaFile = "");
    ~InternalClient() override;

    InternalClient(const InternalClient&) = delete;
    InternalClient& operator=(const InternalClient&) = delete;
    InternalClient(InternalClient&&) = delete;
    InternalClient& operator=(InternalClient&&) = delete;

    void connect(const std::string& ip, unsigned int port);

    // FrameSource
    void onFeedback(const FeedbackMsg& msg) override;

    // TransportClient::Listener
    void onConnected() override;
    void onData(std::span<const uint8_t> data) override;
    void onDisconnected() override;

private:
    std::shared_ptr<TransportClient> m_client;
    std::string m_streamId;
    std::atomic<bool> m_ready{false};
    std::mutex m_listenerMutex;
    Listener* m_listener;
};

} // namespace framedag_base

#endif /* InternalClient_h */

// Copyright (C) <2021> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef InternalClient_h
#define InternalClient_h

#include <atomic>
#include <memory>
#include <string>

#include <logger.h>

#include "MediaFramePipeline.h"
#include "TransportClient.h"

namespace owt_base {

class InternalClient : public FrameSource,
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

    void connect(const std::string& ip, unsigned int port);

    // FrameSource
    void onFeedback(const FeedbackMsg& msg) override;

    // TransportClient::Listener
    void onConnected() override;
    void onData(uint8_t* data, uint32_t len) override;
    void onDisconnected() override;

private:
    std::shared_ptr<TransportClient> m_client;
    std::string m_streamId;
    std::atomic<bool> m_ready{false};
    Listener* m_listener;
};

} /* namespace owt_base */

#endif /* InternalClient_h */

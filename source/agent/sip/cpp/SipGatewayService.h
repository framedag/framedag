// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_SIP_GATEWAY_SERVICE_H_
#define OWT_SIP_GATEWAY_SERVICE_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <grpcpp/grpcpp.h>

#include <internal/InternalClient.h>
#include <internal/InternalServer.h>
#include <logger.h>

#include "SipMessage.h"
#include "SipRtpBridge.h"
#include "sip_gateway.grpc.pb.h"

namespace owt_sip {

struct SipGatewayConfig {
    std::string grpcIp = "127.0.0.1";
    uint16_t grpcPort = 50058;
    std::string sipIp = "127.0.0.1";
    uint16_t sipPort = 5060; // 0 = ephemeral
    std::string internalIp = "127.0.0.1";
    std::string tlsCertFile;
    std::string tlsKeyFile;
    std::string tlsCaFile;
};

class SipGatewayService final : public owt::sip_gateway::SipGateway::Service {
    DECLARE_LOGGER();

public:
    explicit SipGatewayService(SipGatewayConfig config = {});
    ~SipGatewayService() override;

    SipGatewayService(const SipGatewayService&) = delete;
    SipGatewayService& operator=(const SipGatewayService&) = delete;
    SipGatewayService(SipGatewayService&&) = delete;
    SipGatewayService& operator=(SipGatewayService&&) = delete;

    [[nodiscard]] bool start();
    void shutdown();

    [[nodiscard]] uint16_t sipListeningPort() const noexcept { return m_sipListeningPort; }
    [[nodiscard]] uint16_t internalListeningPort() const;

    grpc::Status RegisterAccount(
        grpc::ServerContext* context,
        const owt::sip_gateway::SipRegisterRequest* request,
        owt::sip_gateway::SipAccountStatus* response) override;
    grpc::Status UnregisterAccount(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        owt::SimpleReply* response) override;
    grpc::Status MakeCall(
        grpc::ServerContext* context,
        const owt::sip_gateway::SipMakeCallRequest* request,
        owt::sip_gateway::SipCallInfo* response) override;
    grpc::Status EndCall(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        owt::SimpleReply* response) override;
    grpc::Status ListCalls(
        grpc::ServerContext* context,
        const owt::Empty* request,
        owt::sip_gateway::SipCallList* response) override;
    grpc::Status GetInternalAddress(
        grpc::ServerContext* context,
        const owt::Empty* request,
        owt::AddressReply* response) override;
    grpc::Status ListenToCallEvents(
        grpc::ServerContext* context,
        const owt::IdRequest* request,
        grpc::ServerWriter<owt::sip_gateway::SipCallEvent>* writer) override;

private:
    struct EventQueue {
        std::string filterId;
        std::mutex mutex;
        std::condition_variable cv;
        std::queue<owt::sip_gateway::SipCallEvent> items;
        bool closed = false;
    };

    struct AccountEntry {
        std::string id;
        std::string sipServer;
        uint16_t sipPort = 5060;
        std::string username;
        std::string password;
        std::string displayName;
        std::string roomId;
        std::string sipUri;
        std::string status;
    };

    struct CallEntry {
        std::string callId;
        std::string roomId;
        std::string peerUri;
        std::string direction; // "outbound" | "inbound"
        std::string status;    // "dialing" | "established" | "ended"
        std::string inboundStreamId;
        std::string fromHeader;
        std::string toHeader;
        boost::asio::ip::udp::endpoint peerSigEp;
        bool sharedClient = false;
        std::unique_ptr<SipRtpBridge> rtpBridge;
        std::unique_ptr<owt_base::InternalClient> audioClient;
        std::unique_ptr<owt_base::InternalClient> videoClient;

        // Pending outbound INVITE answer
        std::mutex waitMutex;
        std::condition_variable waitCv;
        bool answerReceived = false;
        int answerCode = 0;
        std::string answerSdp;
        std::string answerToHeader;
    };

    void sipReceiveLoop();
    void handleIncomingSip(std::string_view raw,
                           const boost::asio::ip::udp::endpoint& sender);
    void handleIncomingInvite(const SipMessage& msg,
                              const boost::asio::ip::udp::endpoint& sender);
    void handleIncomingBye(const SipMessage& msg,
                           const boost::asio::ip::udp::endpoint& sender);
    void handleIncomingResponse(const SipMessage& msg,
                                const boost::asio::ip::udp::endpoint& sender);
    void sendSip(const SipMessage& msg, const boost::asio::ip::udp::endpoint& dst);
    void emitCallEvent(const CallEntry& call, const std::string& state);
    void teardownCallResources(const std::shared_ptr<CallEntry>& call);
    owt::sip_gateway::SipCallInfo toProto(const CallEntry& call) const;

    SipGatewayConfig m_config;
    boost::asio::io_context m_ioc;
    boost::asio::ip::udp::socket m_sipSock;
    uint16_t m_sipListeningPort = 0;
    std::unique_ptr<owt_base::InternalServer> m_internalServer;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_shuttingDown{false};
    std::atomic<uint64_t> m_idCounter{1};
    std::jthread m_sipThread;

    std::mutex m_mutex;
    std::unordered_map<std::string, AccountEntry> m_accounts;
    std::unordered_map<std::string, std::shared_ptr<CallEntry>> m_calls;

    std::mutex m_eventMutex;
    std::vector<std::shared_ptr<EventQueue>> m_listeners;
};

} // namespace owt_sip

#endif // OWT_SIP_GATEWAY_SERVICE_H_

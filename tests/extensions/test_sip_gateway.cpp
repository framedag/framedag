// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <poll.h>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <gtest/gtest.h>
#include <grpcpp/grpcpp.h>

#include <SipGatewayService.h>
#include <SipMessage.h>
#include <internal/InternalClient.h>
#include <internal/InternalServer.h>

using namespace std::chrono_literals;

using namespace owt_sip;
using udp = boost::asio::ip::udp;

namespace {

class DummyServerListener final : public owt_base::InternalServer::Listener {
public:
    void onConnected(const std::string&) override {}
    void onDisconnected(const std::string&) override {}
};

class DummyClientListener final : public owt_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

class RelaySource final : public owt_base::FrameSource, public owt_base::FrameDestination {
public:
    void onFrame(const owt_base::Frame& f) override { deliverFrame(f); }
};

class CountingDest final : public owt_base::FrameDestination {
public:
    std::atomic<int> count{0};
    void onFrame(const owt_base::Frame& f) override
    {
        if (f.length > 0) {
            count.fetch_add(1, std::memory_order_relaxed);
        }
    }
};

std::string startGrpcServer(grpc::Service* svc, std::unique_ptr<grpc::Server>& outServer)
{
    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(svc);
    outServer = builder.BuildAndStart();
    return "127.0.0.1:" + std::to_string(port);
}

std::vector<uint8_t> makeRtpPacket(uint8_t pt, uint16_t seq, uint32_t ts, std::span<const uint8_t> payload)
{
    std::vector<uint8_t> pkt(12 + payload.size());
    pkt[0] = 0x80;
    pkt[1] = pt;
    pkt[2] = static_cast<uint8_t>((seq >> 8) & 0xFF);
    pkt[3] = static_cast<uint8_t>(seq & 0xFF);
    pkt[4] = static_cast<uint8_t>((ts >> 24) & 0xFF);
    pkt[5] = static_cast<uint8_t>((ts >> 16) & 0xFF);
    pkt[6] = static_cast<uint8_t>((ts >> 8) & 0xFF);
    pkt[7] = static_cast<uint8_t>(ts & 0xFF);
    pkt[8] = 0x12; pkt[9] = 0x34; pkt[10] = 0x56; pkt[11] = 0x78;
    std::memcpy(pkt.data() + 12, payload.data(), payload.size());
    return pkt;
}

} // namespace

TEST(SipGatewayTest, OutboundAndInboundCallsWithBidirectionalRtp)
{
    owt_sip::SipGatewayConfig cfg;
    cfg.sipIp = "127.0.0.1";
    cfg.sipPort = 0; // ephemeral
    owt_sip::SipGatewayService gw(cfg);
    ASSERT_TRUE(gw.start());
    const uint16_t gwSipPort = gw.sipListeningPort();
    ASSERT_GT(gwSipPort, 0u);

    std::unique_ptr<grpc::Server> server;
    const std::string grpcAddr = startGrpcServer(&gw, server);
    auto stub = owt::sip_gateway::SipGateway::NewStub(
        grpc::CreateChannel(grpcAddr, grpc::InsecureChannelCredentials()));

    boost::asio::io_context ioc;
    const auto loopback = boost::asio::ip::make_address("127.0.0.1");
    udp::endpoint gwEp(loopback, gwSipPort);

    // 1. OPTIONS check
    {
        udp::socket cli(ioc, udp::endpoint(loopback, 0));
        SipMessage opt;
        opt.isRequest = true;
        opt.method = "OPTIONS";
        opt.requestUri = "sip:owt@127.0.0.1:" + std::to_string(gwSipPort);
        opt.setHeader("Via", "SIP/2.0/UDP 127.0.0.1:5069;branch=z9hG4bKopt1");
        opt.setHeader("From", "<sip:test@127.0.0.1>;tag=t1");
        opt.setHeader("To", "<sip:owt@127.0.0.1>");
        opt.setHeader("Call-ID", "opt-1");
        opt.setHeader("CSeq", "1 OPTIONS");
        const std::string raw = serializeSipMessage(opt);
        cli.send_to(boost::asio::buffer(raw), gwEp);
        std::array<char, 4096> buf{};
        udp::endpoint from;
        const size_t n = cli.receive_from(boost::asio::buffer(buf), from);
        auto rep = parseSipMessage(std::string_view(buf.data(), n));
        ASSERT_TRUE(rep.has_value());
        EXPECT_EQ(rep->statusCode, 200);
    }

    // 2. Outbound call (MakeCall -> mock UAS replies 200 OK -> ACK -> bidirectional RTP -> EndCall/BYE)
    {
        udp::socket uasSig(ioc, udp::endpoint(loopback, 0));
        udp::socket uasAudio(ioc, udp::endpoint(loopback, 0));
        const uint16_t uasSigPort = uasSig.local_endpoint().port();
        const uint16_t uasAudioPort = uasAudio.local_endpoint().port();

        std::atomic<bool> sawInvite{false};
        std::atomic<bool> sawAck{false};
        std::atomic<bool> sawBye{false};
        std::atomic<int> rtpFromGw{0};
        uint16_t gwAudioPort = 0;

        std::jthread uasThread([&] {
            std::array<char, 8192> buf{};
            udp::endpoint from;
            while (!sawBye.load()) {
                struct pollfd pfd{};
                pfd.fd = uasSig.native_handle();
                pfd.events = POLLIN;
                const int pr = ::poll(&pfd, 1, 50);
                if (pr <= 0 || !(pfd.revents & POLLIN)) {
                    continue;
                }
                boost::system::error_code ec;
                const size_t n = uasSig.receive_from(boost::asio::buffer(buf), from, 0, ec);
                if (ec) continue;
                auto msg = parseSipMessage(std::string_view(buf.data(), n));
                if (!msg || !msg->isRequest) continue;
                if (msg->method == "INVITE") {
                    sawInvite.store(true);
                    const auto sdp = parseSipSdp(msg->body);
                    gwAudioPort = sdp.audioPort;
                    SipMessage ok;
                    ok.isRequest = false;
                    ok.statusCode = 200;
                    ok.reasonPhrase = "OK";
                    ok.setHeader("Via", msg->getHeader("Via"));
                    ok.setHeader("From", msg->getHeader("From"));
                    ok.setHeader("To", msg->getHeader("To") + ";tag=uas1");
                    ok.setHeader("Call-ID", msg->getHeader("Call-ID"));
                    ok.setHeader("CSeq", msg->getHeader("CSeq"));
                    ok.setHeader("Content-Type", "application/sdp");
                    ok.body = buildSipSdp("127.0.0.1", uasAudioPort, 0, "MockUAS");
                    const std::string raw = serializeSipMessage(ok);
                    uasSig.send_to(boost::asio::buffer(raw), from);
                } else if (msg->method == "ACK") {
                    sawAck.store(true);
                } else if (msg->method == "BYE") {
                    sawBye.store(true);
                    SipMessage ok;
                    ok.isRequest = false;
                    ok.statusCode = 200;
                    ok.reasonPhrase = "OK";
                    ok.setHeader("Via", msg->getHeader("Via"));
                    ok.setHeader("From", msg->getHeader("From"));
                    ok.setHeader("To", msg->getHeader("To"));
                    ok.setHeader("Call-ID", msg->getHeader("Call-ID"));
                    ok.setHeader("CSeq", msg->getHeader("CSeq"));
                    const std::string raw = serializeSipMessage(ok);
                    uasSig.send_to(boost::asio::buffer(raw), from);
                }
            }
        });

        std::atomic<bool> stopRtp{false};
        std::jthread rtpRx([&] {
            std::array<char, 2048> buf{};
            udp::endpoint from;
            while (!stopRtp.load()) {
                struct pollfd pfd{};
                pfd.fd = uasAudio.native_handle();
                pfd.events = POLLIN;
                const int pr = ::poll(&pfd, 1, 50);
                if (pr <= 0 || !(pfd.revents & POLLIN)) {
                    continue;
                }
                boost::system::error_code ec;
                const size_t n = uasAudio.receive_from(boost::asio::buffer(buf), from, 0, ec);
                if (ec) continue;
                if (n >= 12) rtpFromGw.fetch_add(1);
            }
        });

        DummyServerListener srvListener;
        owt_base::InternalServer roomMedia("tcp", 0, 0, &srvListener);
        RelaySource roomAudioSrc;
        roomMedia.addSource("room_aud", &roomAudioSrc);

        grpc::ClientContext mctx;
        owt::sip_gateway::SipMakeCallRequest mreq;
        mreq.set_callid("call_out_1");
        mreq.set_roomid("room-sip");
        mreq.set_peeruri("sip:bob@127.0.0.1:" + std::to_string(uasSigPort));
        mreq.set_audioin(true);
        mreq.set_videoin(false);
        mreq.mutable_audiosource()->set_id("room_aud");
        mreq.mutable_audiosource()->set_ip("127.0.0.1");
        mreq.mutable_audiosource()->set_port(static_cast<int32_t>(roomMedia.getListeningPort()));
        owt::sip_gateway::SipCallInfo mrep;
        ASSERT_TRUE(stub->MakeCall(&mctx, mreq, &mrep).ok());
        EXPECT_EQ(mrep.status(), "established");

        std::this_thread::sleep_for(150ms);

        // Send outbound audio from room -> GW -> UAS
        std::vector<uint8_t> pcmu(160, 0x7F);
        for (int i = 0; i < 5; ++i) {
            owt_base::Frame af{};
            af.format = owt_base::FRAME_FORMAT_PCMU;
            af.payload = pcmu.data();
            af.length = static_cast<uint32_t>(pcmu.size());
            af.timeStamp = static_cast<uint32_t>(i * 160);
            roomAudioSrc.onFrame(af);
            std::this_thread::sleep_for(10ms);
        }

        // Send inbound RTP from UAS -> GW -> InternalServer
        DummyClientListener cliListener;
        CountingDest inDest;
        owt_base::InternalClient inCli(mrep.inboundstreamid(), "tcp", mrep.internalip(),
                                       static_cast<unsigned int>(mrep.internalport()), &cliListener);
        inCli.addAudioDestination(&inDest);
        std::this_thread::sleep_for(100ms);
        ASSERT_GT(gwAudioPort, 0u);
        for (int i = 0; i < 5; ++i) {
            auto pkt = makeRtpPacket(0, static_cast<uint16_t>(i + 1), static_cast<uint32_t>(i * 160), pcmu);
            uasAudio.send_to(boost::asio::buffer(pkt), udp::endpoint(loopback, gwAudioPort));
            std::this_thread::sleep_for(10ms);
        }

        for (int i = 0; i < 20 && (rtpFromGw.load() == 0 || inDest.count.load() == 0); ++i) {
            std::this_thread::sleep_for(20ms);
        }
        EXPECT_TRUE(sawInvite.load());
        EXPECT_TRUE(sawAck.load());
        EXPECT_GT(rtpFromGw.load(), 0);
        EXPECT_GT(inDest.count.load(), 0);
        inCli.removeAudioDestination(&inDest);

        grpc::ClientContext ectx;
        owt::IdRequest ereq;
        ereq.set_id("call_out_1");
        owt::SimpleReply erep;
        ASSERT_TRUE(stub->EndCall(&ectx, ereq, &erep).ok());

        for (int i = 0; i < 20 && !sawBye.load(); ++i) {
            std::this_thread::sleep_for(20ms);
        }
        EXPECT_TRUE(sawBye.load());

        stopRtp.store(true);
        rtpRx.join();
        uasThread.join();
        boost::system::error_code ec;
        uasAudio.cancel(ec);
        uasAudio.close(ec);
        uasSig.cancel(ec);
        uasSig.close(ec);
    }

    // 3. Inbound INVITE from mock UAC -> GW responds 100/200 -> BYE
    {
        udp::socket uac(ioc, udp::endpoint(loopback, 0));
        udp::socket uacRtp(ioc, udp::endpoint(loopback, 0));
        SipMessage inv;
        inv.isRequest = true;
        inv.method = "INVITE";
        inv.requestUri = "sip:room@127.0.0.1:" + std::to_string(gwSipPort);
        inv.setHeader("Via", "SIP/2.0/UDP 127.0.0.1:" + std::to_string(uac.local_endpoint().port()) + ";branch=z9hG4bKin1");
        inv.setHeader("From", "<sip:alice@127.0.0.1>;tag=uac1");
        inv.setHeader("To", "<sip:room@127.0.0.1>");
        inv.setHeader("Call-ID", "call_in_1");
        inv.setHeader("CSeq", "1 INVITE");
        inv.setHeader("Content-Type", "application/sdp");
        inv.body = buildSipSdp("127.0.0.1", uacRtp.local_endpoint().port(), 0, "MockUAC");
        const std::string rawInv = serializeSipMessage(inv);
        uac.send_to(boost::asio::buffer(rawInv), gwEp);

        bool got200 = false;
        std::array<char, 8192> buf{};
        udp::endpoint from;
        for (int i = 0; i < 4 && !got200; ++i) {
            const size_t n = uac.receive_from(boost::asio::buffer(buf), from);
            auto rep = parseSipMessage(std::string_view(buf.data(), n));
            if (rep && !rep->isRequest && rep->statusCode == 200) {
                got200 = true;
            }
        }
        EXPECT_TRUE(got200);

        SipMessage bye;
        bye.isRequest = true;
        bye.method = "BYE";
        bye.requestUri = "sip:room@127.0.0.1:" + std::to_string(gwSipPort);
        bye.setHeader("Via", "SIP/2.0/UDP 127.0.0.1:" + std::to_string(uac.local_endpoint().port()) + ";branch=z9hG4bKinbye");
        bye.setHeader("From", "<sip:alice@127.0.0.1>;tag=uac1");
        bye.setHeader("To", "<sip:room@127.0.0.1>");
        bye.setHeader("Call-ID", "call_in_1");
        bye.setHeader("CSeq", "2 BYE");
        const std::string rawBye = serializeSipMessage(bye);
        uac.send_to(boost::asio::buffer(rawBye), gwEp);
        const size_t n = uac.receive_from(boost::asio::buffer(buf), from);
        auto byeRep = parseSipMessage(std::string_view(buf.data(), n));
        ASSERT_TRUE(byeRep.has_value());
        EXPECT_EQ(byeRep->statusCode, 200);
    }

    gw.shutdown();
    server->Shutdown();
}

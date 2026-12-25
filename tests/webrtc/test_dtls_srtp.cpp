// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

#include "DtlsSrtpTransport.h"


using namespace std::chrono_literals;
using namespace framedag_webrtc;

TEST(DtlsSrtpTest, HandshakeAndBidirectionalRtpRtcpProtection) {
    auto clientCert = DtlsCertificate::generate();
    auto serverCert = DtlsCertificate::generate();
    ASSERT_NE(clientCert, nullptr);
    ASSERT_NE(serverCert, nullptr);
    EXPECT_FALSE(clientCert->fingerprintSha256().empty());
    EXPECT_FALSE(serverCert->fingerprintSha256().empty());

    std::mutex mtx;
    std::condition_variable cv;
    bool clientReady = false;
    bool serverReady = false;
    std::string failReason;

    std::vector<uint8_t> serverGotRtp;
    std::vector<uint8_t> serverGotRtcp;
    std::vector<uint8_t> clientGotRtp;

    std::unique_ptr<DtlsSrtpTransport> client;
    std::unique_ptr<DtlsSrtpTransport> server;

    std::vector<uint8_t> lastWireToServer;

    DtlsSrtpTransport::Callbacks clientCbs;
    clientCbs.sendPacket = [&](std::span<const uint8_t> data) {
        if (DtlsSrtpTransport::isRtpOrRtcpPacket(data)) {
            std::scoped_lock lock(mtx);
            lastWireToServer.assign(data.begin(), data.end());
        }
        server->onIncomingPacket(data);
    };
    clientCbs.onReady = [&]() {
        std::scoped_lock lock(mtx);
        clientReady = true;
        cv.notify_all();
    };
    clientCbs.onFailed = [&](const std::string& reason) {
        std::scoped_lock lock(mtx);
        failReason = "client: " + reason;
        cv.notify_all();
    };
    clientCbs.onRtp = [&](std::span<const uint8_t> data) {
        std::scoped_lock lock(mtx);
        clientGotRtp.assign(data.begin(), data.end());
        cv.notify_all();
    };

    DtlsSrtpTransport::Callbacks serverCbs;
    serverCbs.sendPacket = [&](std::span<const uint8_t> data) {
        client->onIncomingPacket(data);
    };
    serverCbs.onReady = [&]() {
        std::scoped_lock lock(mtx);
        serverReady = true;
        cv.notify_all();
    };
    serverCbs.onFailed = [&](const std::string& reason) {
        std::scoped_lock lock(mtx);
        failReason = "server: " + reason;
        cv.notify_all();
    };
    serverCbs.onRtp = [&](std::span<const uint8_t> data) {
        std::scoped_lock lock(mtx);
        serverGotRtp.assign(data.begin(), data.end());
        cv.notify_all();
    };
    serverCbs.onRtcp = [&](std::span<const uint8_t> data) {
        std::scoped_lock lock(mtx);
        serverGotRtcp.assign(data.begin(), data.end());
        cv.notify_all();
    };

    client = std::make_unique<DtlsSrtpTransport>(DtlsSrtpTransport::Role::Client, clientCert, std::move(clientCbs));
    server = std::make_unique<DtlsSrtpTransport>(DtlsSrtpTransport::Role::Server, serverCert, std::move(serverCbs));

    client->setRemoteFingerprint(serverCert->fingerprintSha256());
    server->setRemoteFingerprint(clientCert->fingerprintSha256());

    ASSERT_TRUE(server->startHandshake());
    ASSERT_TRUE(client->startHandshake());

    {
        std::unique_lock<std::mutex> lock(mtx);
        ASSERT_TRUE(cv.wait_for(lock, 5s, [&]() {
            return (clientReady && serverReady) || !failReason.empty();
        }));
        ASSERT_TRUE(failReason.empty()) << failReason;
    }

    // Send RTP client -> server
    const std::vector<uint8_t> rtp = {
        0x80, 0x60, 0x00, 0x01, 0x00, 0x00, 0x23, 0x28,
        0x11, 0x22, 0x33, 0x44, 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02
    };
    ASSERT_TRUE(client->protectAndSendRtp(rtp));
    EXPECT_EQ(serverGotRtp, rtp);

    // Send RTCP client -> server (PT=200 SR)
    const std::vector<uint8_t> rtcp = {
        0x80, 0xC8, 0x00, 0x06, 0x11, 0x22, 0x33, 0x44,
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08
    };
    ASSERT_TRUE(client->protectAndSendRtcp(rtcp));
    EXPECT_EQ(serverGotRtcp, rtcp);

    // Send RTP server -> client
    const std::vector<uint8_t> rtp2 = {
        0x80, 0x61, 0x00, 0x02, 0x00, 0x00, 0x30, 0x00,
        0x55, 0x66, 0x77, 0x88, 0xCA, 0xFE, 0xBA, 0xBE
    };
    ASSERT_TRUE(server->protectAndSendRtp(rtp2));
    EXPECT_EQ(clientGotRtp, rtp2);

    // Verify tampered SRTP packet is rejected
    serverGotRtp.clear();
    ASSERT_FALSE(lastWireToServer.empty());
    lastWireToServer.back() ^= 0xFF;
    server->onIncomingPacket(lastWireToServer);
    EXPECT_TRUE(serverGotRtp.empty());

    client->close();
    server->close();
}

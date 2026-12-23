// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>
#include <grpcpp/grpcpp.h>

#include <ConferenceAgentService.h>
#include <internal/InternalClient.h>

using namespace std::chrono_literals;

using namespace framedag_base;

namespace {

class DummyClientListener final : public InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

class RelaySource final : public FrameSource, public FrameDestination {
public:
    void onFrame(const Frame& f) override { deliverFrame(f); }
};

class CountingDest final : public FrameDestination {
public:
    std::atomic<int> frames{0};
    void onFrame(const Frame& f) override
    {
        if (f.length > 0) {
            frames.fetch_add(1, std::memory_order_relaxed);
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

void runCascadeScenario(bool useTls)
{
    std::string certFile, keyFile;
    if (useTls) {
        certFile = "/tmp/framedag_cascade_cert.pem";
        keyFile = "/tmp/framedag_cascade_key.pem";
        const std::string cmd =
            "openssl req -x509 -newkey rsa:2048 -nodes -keyout " + keyFile +
            " -out " + certFile + " -days 1 -subj /CN=127.0.0.1 2>/dev/null";
        ASSERT_EQ(std::system(cmd.c_str()), 0);
    }

    framedag_conference::ConferenceAgentConfig cfgA;
    cfgA.workerId = "conf-A";
    cfgA.defaultMixViews.clear();
    cfgA.tlsCertFile = certFile;
    cfgA.tlsKeyFile = keyFile;
    framedag_conference::ConferenceAgentService svcA(cfgA);

    framedag_conference::ConferenceAgentConfig cfgB;
    cfgB.workerId = "conf-B";
    cfgB.defaultMixViews.clear();
    cfgB.tlsCaFile = certFile;
    framedag_conference::ConferenceAgentService svcB(cfgB);

    std::unique_ptr<grpc::Server> srvA, srvB;
    const std::string addrA = startGrpcServer(&svcA, srvA);
    const std::string addrB = startGrpcServer(&svcB, srvB);

    RelaySource srcA;
    const uint16_t portA = svcA.cascadeBridge()->listeningPort();
    ASSERT_GT(portA, 0u);
    ASSERT_TRUE(svcA.cascadeBridge()->exposeLocalSource("stream_from_A", &srcA));
    svcA.registerExternalStreamForCascade("stream_from_A", "127.0.0.1", portA, true, true);

    auto stubB = framedag::conference_agent::ConferenceAgent::NewStub(
        grpc::CreateChannel(addrB, grpc::InsecureChannelCredentials()));

    grpc::ClientContext cctx;
    framedag::conference_agent::CascadeRequest creq;
    creq.set_id(useTls ? "cas_tls_1" : "cas_plain_1");
    creq.set_remoteconferenceaddress(addrA);
    creq.set_remoteroomid("room-A");
    creq.set_remotestreamid("stream_from_A");
    creq.set_usetls(useTls);
    creq.set_tlscafile(certFile);
    framedag::conference_agent::CascadeInfo crep;
    auto st = stubB->StartCascade(&cctx, creq, &crep);
    ASSERT_TRUE(st.ok()) << st.error_message();
    EXPECT_EQ(crep.status(), "active");

    // Get local stream address on Cluster B and pull frames as a subscriber
    grpc::ClientContext actx;
    framedag::IdRequest areq;
    areq.set_id(crep.localstreamid());
    framedag::AddressReply arep;
    ASSERT_TRUE(stubB->GetStreamInternalAddress(&actx, areq, &arep).ok());
    ASSERT_GT(arep.port(), 0);

    DummyClientListener cliListener;
    CountingDest dest;
    InternalClient subClient(crep.localstreamid(), "tcp", arep.ip(),
                             static_cast<unsigned int>(arep.port()), &cliListener);
    subClient.addVideoDestination(&dest);
    std::this_thread::sleep_for(200ms);

    const std::array<uint8_t, 64> payload{0x30, 0x01, 0x02, 0x03};
    for (int i = 0; i < 10; ++i) {
        Frame vf{};
        vf.format = FRAME_FORMAT_VP8;
        vf.payload = const_cast<uint8_t*>(payload.data());
        vf.length = static_cast<uint32_t>(payload.size());
        vf.timeStamp = static_cast<uint32_t>(i * 3000);
        vf.additionalInfo.video.width = 160;
        vf.additionalInfo.video.height = 120;
        vf.additionalInfo.video.isKeyFrame = (i == 0);
        srcA.onFrame(vf);
        std::this_thread::sleep_for(10ms);
    }

    for (int i = 0; i < 30 && dest.frames.load() < 5; ++i) {
        std::this_thread::sleep_for(20ms);
    }
    EXPECT_GE(dest.frames.load(), 5);
    subClient.removeVideoDestination(&dest);

    grpc::ClientContext sctx;
    framedag::IdRequest sreq;
    sreq.set_id(crep.id());
    framedag::SimpleReply srep;
    ASSERT_TRUE(stubB->StopCascade(&sctx, sreq, &srep).ok());

    svcB.shutdown();
    srvB->Shutdown();
    svcA.shutdown();
    srvA->Shutdown();

    if (useTls) {
        std::remove(certFile.c_str());
        std::remove(keyFile.c_str());
    }
}

} // namespace

TEST(CascadingTest, PlaintextCrossClusterCascade)
{
    runCascadeScenario(false);
}

TEST(CascadingTest, TlsCrossClusterCascade)
{
    runCascadeScenario(true);
}

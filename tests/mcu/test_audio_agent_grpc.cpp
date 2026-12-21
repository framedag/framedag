// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include <InternalClient.h>
#include <InternalServer.h>
#include <MediaFramePipeline.h>

#include "AudioAgentService.h"
#include "AudioCodec.h"

namespace {

constexpr double kPi = 3.14159265358979323846;

std::vector<uint8_t> encodeOpusTone(owt_audio::AudioEncoder& enc, double freqHz, double amp)
{
    std::vector<int16_t> pcm(static_cast<size_t>(owt_audio::kMixInterleavedSamples));
    for (int i = 0; i < owt_audio::kMixSamplesPerChannel; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(owt_audio::kMixSampleRate);
        const auto s = static_cast<int16_t>(amp * std::sin(2.0 * kPi * freqHz * t));
        pcm[static_cast<size_t>(i) * 2] = s;
        pcm[static_cast<size_t>(i) * 2 + 1] = s;
    }
    std::vector<uint8_t> out;
    enc.encode(pcm.data(), owt_audio::kMixSamplesPerChannel, out);
    return out;
}

class SimpleSource final : public owt_base::FrameSource {
public:
    void push(owt_base::FrameFormat fmt, std::vector<uint8_t>& data, uint32_t ts)
    {
        owt_base::Frame f{};
        f.format = fmt;
        f.payload = data.data();
        f.length = static_cast<uint32_t>(data.size());
        f.timeStamp = ts;
        deliverFrame(f);
    }
};

class NoopServerListener final : public owt_base::InternalServer::Listener {
public:
    void onConnected(const std::string& /*id*/) override {}
    void onDisconnected(const std::string& /*id*/) override {}
};

class NoopClientListener final : public owt_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

} // namespace

TEST(AudioAgentGrpcTest, FullRpcLifecycleTcpMixingAndVad)
{
    owt_audio::AudioAgentConfig cfg;
    cfg.internalIp = "127.0.0.1";
    cfg.internalMinPort = 0;
    cfg.internalMaxPort = 0;
    owt_audio::AudioAgentService service(cfg);

    int selectedPort = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &selectedPort);
    builder.RegisterService(&service);
    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    ASSERT_NE(server, nullptr);
    ASSERT_GT(selectedPort, 0);

    auto channel = grpc::CreateChannel(
        "127.0.0.1:" + std::to_string(selectedPort), grpc::InsecureChannelCredentials());
    auto stub = owt::audio_agent::AudioAgent::NewStub(channel);

    // 1. GetInternalAddress
    owt::AddressReply addrReply;
    {
        grpc::ClientContext ctx;
        ASSERT_TRUE(stub->GetInternalAddress(&ctx, owt::Empty{}, &addrReply).ok());
        EXPECT_GT(addrReply.port(), 0);
    }

    // 2. Init
    {
        grpc::ClientContext ctx;
        owt::InitRequest req;
        req.set_id("mixer-1");
        req.set_type("mixing");
        req.set_domain("room-a");
        owt::audio_agent::InitReply reply;
        ASSERT_TRUE(stub->Init(&ctx, req, &reply).ok());
        EXPECT_GT(reply.codecs_size(), 0);
    }

    // 3. ListenToNotifications
    std::atomic<bool> gotVadNotif{false};
    std::string vadStreamId;
    std::mutex vadMutex;
    std::condition_variable vadCv;
    grpc::ClientContext listenCtx;
    std::thread listenThread([&] {
        owt::ListenRequest lreq;
        lreq.set_id("ctrl-1");
        auto reader = stub->ListenToNotifications(&listenCtx, lreq);
        owt::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (notif.name() == "onAudioActiveness") {
                owt::audio_agent::AudioActivenessData data;
                if (notif.data().UnpackTo(&data)) {
                    std::lock_guard<std::mutex> lock(vadMutex);
                    vadStreamId = data.activeaudioid();
                    gotVadNotif.store(true, std::memory_order_release);
                    vadCv.notify_all();
                }
            }
        }
    });

    // 4. EnableVAD
    {
        grpc::ClientContext ctx;
        owt::audio_agent::EnableVADRequest req;
        req.set_periodms(60);
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->EnableVAD(&ctx, req, &reply).ok());
    }

    // 5. Add two Opus inputs
    NoopServerListener srvListener;
    owt_base::InternalServer upstream("tcp", 0, 0, &srvListener);
    SimpleSource srcA, srcB;
    upstream.addSource("pubA", &srcA);
    upstream.addSource("pubB", &srcB);

    for (const char* id : {"inA", "inB"}) {
        grpc::ClientContext ctx;
        owt::AddInputRequest req;
        req.set_id(id);
        req.set_type("internal");
        req.mutable_media()->mutable_audio()->set_codec("opus_48000_2");
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->AddInput(&ctx, req, &reply).ok());
    }

    // 6. Linkup both inputs over real TCP
    for (const auto& [inId, pubId] : std::vector<std::pair<std::string, std::string>>{
             {"inA", "pubA"}, {"inB", "pubB"}}) {
        grpc::ClientContext ctx;
        owt::LinkupRequest req;
        req.set_id(inId);
        auto* a = req.mutable_from()->mutable_audio();
        a->set_id(pubId);
        a->set_ip("127.0.0.1");
        a->set_port(static_cast<int32_t>(upstream.getListeningPort()));
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->Linkup(&ctx, req, &reply).ok());
    }

    // 7. Generate mixed Opus output
    std::string outId;
    {
        grpc::ClientContext ctx;
        owt::GenerateRequest req;
        req.set_id("");
        req.mutable_media()->mutable_audio()->mutable_format()->set_codec("opus_48000_2");
        owt::GenerateReply reply;
        ASSERT_TRUE(stub->Generate(&ctx, req, &reply).ok());
        outId = reply.id();
        ASSERT_FALSE(outId.empty());
    }

    // 8. Connect downstream InternalClient and verify decodable Opus output
    std::mutex rxMutex;
    std::condition_variable rxCv;
    std::vector<uint8_t> firstOpus;

    class RxSink final : public owt_base::FrameDestination {
    public:
        RxSink(std::mutex& m, std::condition_variable& cv, std::vector<uint8_t>& buf)
            : m_mutex(m), m_cv(cv), m_buf(buf) {}
        void onFrame(const owt_base::Frame& frame) override
        {
            if (frame.format == owt_base::FRAME_FORMAT_OPUS && frame.payload && frame.length > 0) {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_buf.empty()) {
                    m_buf.assign(frame.payload, frame.payload + frame.length);
                    m_cv.notify_all();
                }
            }
        }
    private:
        std::mutex& m_mutex;
        std::condition_variable& m_cv;
        std::vector<uint8_t>& m_buf;
    } rxSink(rxMutex, rxCv, firstOpus);

    NoopClientListener cliListener;
    owt_base::InternalClient downstream(
        outId, "tcp", "127.0.0.1", static_cast<unsigned int>(addrReply.port()), &cliListener);
    downstream.addAudioDestination(&rxSink);

    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    owt_audio::AudioEncoder encA, encB;
    ASSERT_TRUE(encA.init(owt_base::FRAME_FORMAT_OPUS));
    ASSERT_TRUE(encB.init(owt_base::FRAME_FORMAT_OPUS));
    for (int i = 0; i < 8; ++i) {
        auto pktA = encodeOpusTone(encA, 440.0, 2000.0);
        auto pktB = encodeOpusTone(encB, 880.0, 14000.0);
        srcA.push(owt_base::FRAME_FORMAT_OPUS, pktA, static_cast<uint32_t>(i * 960));
        srcB.push(owt_base::FRAME_FORMAT_OPUS, pktB, static_cast<uint32_t>(i * 960));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    {
        std::unique_lock<std::mutex> lock(rxMutex);
        ASSERT_TRUE(rxCv.wait_for(lock, std::chrono::seconds(3), [&] {
            return !firstOpus.empty();
        }));
    }

    owt_audio::AudioDecoder verifyDec;
    ASSERT_TRUE(verifyDec.init(owt_base::FRAME_FORMAT_OPUS));
    std::vector<int16_t> pcm;
    ASSERT_TRUE(verifyDec.decode(firstOpus.data(), firstOpus.size(), pcm));
    EXPECT_EQ(pcm.size(), static_cast<size_t>(owt_audio::kMixInterleavedSamples));

    {
        std::unique_lock<std::mutex> lock(vadMutex);
        EXPECT_TRUE(vadCv.wait_for(lock, std::chrono::seconds(3), [&] {
            return gotVadNotif.load(std::memory_order_acquire);
        }));
        EXPECT_EQ(vadStreamId, "inB");
    }

    // 9. Teardown RPCs
    {
        grpc::ClientContext ctx;
        owt::audio_agent::InputActiveRequest req;
        req.set_id("inA");
        req.set_active(false);
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->SetInputActive(&ctx, req, &reply).ok());
    }
    for (const char* id : {"inA", "inB"}) {
        grpc::ClientContext ctx;
        owt::CutoffRequest creq;
        creq.set_id(id);
        owt::SimpleReply reply;
        EXPECT_TRUE(stub->Cutoff(&ctx, creq, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        owt::DegenerateRequest req;
        req.set_id(outId);
        owt::SimpleReply reply;
        EXPECT_TRUE(stub->Degenerate(&ctx, req, &reply).ok());
    }
    for (const char* id : {"inA", "inB"}) {
        grpc::ClientContext ctx;
        owt::RemoveInputRequest req;
        req.set_id(id);
        owt::SimpleReply reply;
        EXPECT_TRUE(stub->RemoveInput(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        owt::SimpleReply reply;
        EXPECT_TRUE(stub->Deinit(&ctx, owt::Empty{}, &reply).ok());
    }

    downstream.removeAudioDestination(&rxSink);
    listenCtx.TryCancel();
    listenThread.join();
    service.shutdown();
    server->Shutdown();
}

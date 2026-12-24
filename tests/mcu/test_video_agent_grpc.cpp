// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include <FFmpegFrameDecoder.h>
#include <FFmpegFrameEncoder.h>
#include <I420Buffer.h>
#include <InternalClient.h>
#include <InternalServer.h>

#include "VideoAgentService.h"


using namespace std::chrono_literals;
namespace {

std::shared_ptr<framedag_base::I420Buffer> makeSolidI420(int w, int h, uint8_t yVal)
{
    auto buf = framedag_base::I420Buffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        std::memset(buf->MutableDataY() + y * buf->StrideY(), yVal, static_cast<size_t>(w));
    }
    const int cw = buf->ChromaWidth();
    const int ch = buf->ChromaHeight();
    for (int y = 0; y < ch; ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), 128, static_cast<size_t>(cw));
        std::memset(buf->MutableDataV() + y * buf->StrideV(), 128, static_cast<size_t>(cw));
    }
    return buf;
}

std::vector<uint8_t> encodeOneVp8(std::shared_ptr<framedag_base::I420Buffer> buf, uint32_t ts)
{
    class Cap final : public framedag_base::FrameDestination {
    public:
        std::vector<uint8_t> data;
        void onFrame(const framedag_base::Frame& f) override
        {
            if (f.format == framedag_base::FRAME_FORMAT_VP8 && f.payload && f.length > 0) {
                data.assign(f.payload, f.payload + f.length);
            }
        }
    } cap;

    framedag_base::FFmpegFrameEncoder enc(framedag_base::FRAME_FORMAT_VP8);
    int32_t sid = enc.generateStream(static_cast<uint32_t>(buf->width()),
                                     static_cast<uint32_t>(buf->height()),
                                     15, 400, 1, &cap);
    if (sid < 0) {
        return {};
    }
    framedag_base::RawVideoFrame raw{buf, ts};
    framedag_base::Frame f{};
    f.format = framedag_base::FRAME_FORMAT_I420;
    f.payload = reinterpret_cast<uint8_t*>(&raw);
    f.timeStamp = ts;
    enc.onFrame(f);
    enc.degenerateStream(sid);
    return cap.data;
}

class SimpleVideoSource final : public framedag_base::FrameSource {
public:
    void push(std::vector<uint8_t>& vp8, uint32_t ts, uint16_t w, uint16_t h)
    {
        framedag_base::Frame f{};
        f.format = framedag_base::FRAME_FORMAT_VP8;
        f.payload = vp8.data();
        f.length = static_cast<uint32_t>(vp8.size());
        f.timeStamp = ts;
        f.additionalInfo.video.width = w;
        f.additionalInfo.video.height = h;
        f.additionalInfo.video.isKeyFrame = true;
        deliverFrame(f);
    }
};

class NoopServerListener final : public framedag_base::InternalServer::Listener {
public:
    void onConnected(const std::string& /*id*/) override {}
    void onDisconnected(const std::string& /*id*/) override {}
};

class NoopClientListener final : public framedag_base::InternalClient::Listener {
public:
    void onConnected() override {}
    void onDisconnected() override {}
};

} // namespace

TEST(VideoAgentGrpcTest, FullRpcLifecycleLayoutAndTcpCompositing)
{
    framedag_video::VideoAgentConfig cfg;
    cfg.internalIp = "127.0.0.1";
    cfg.internalMinPort = 0;
    cfg.internalMaxPort = 0;
    cfg.defaultWidth = 320;
    cfg.defaultHeight = 160;
    cfg.defaultFramerate = 15;
    framedag_video::VideoAgentService service(cfg);

    int selectedPort = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &selectedPort);
    builder.RegisterService(&service);
    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    ASSERT_NE(server, nullptr);
    ASSERT_GT(selectedPort, 0);

    auto channel = grpc::CreateChannel(
        "127.0.0.1:" + std::to_string(selectedPort), grpc::InsecureChannelCredentials());
    auto stub = framedag::video_agent::VideoAgent::NewStub(channel);

    // 1. GetInternalAddress
    framedag::AddressReply addrReply;
    {
        grpc::ClientContext ctx;
        ASSERT_TRUE(stub->GetInternalAddress(&ctx, framedag::Empty{}, &addrReply).ok());
        EXPECT_GT(addrReply.port(), 0);
    }

    // 2. Init
    {
        grpc::ClientContext ctx;
        framedag::InitRequest req;
        req.set_id("vmix-1");
        req.set_type("mixing");
        req.set_domain("session-v");
        framedag::video_agent::InitReply reply;
        ASSERT_TRUE(stub->Init(&ctx, req, &reply).ok());
        EXPECT_GT(reply.codecs().encode_size(), 0);
        EXPECT_GT(reply.codecs().decode_size(), 0);
    }

    // 3. ListenToNotifications
    std::atomic<int> layoutEvents{0};
    std::mutex layoutMutex;
    std::condition_variable layoutCv;
    grpc::ClientContext listenCtx;
    std::jthread listenThread([&] {
        framedag::ListenRequest lreq;
        lreq.set_id("ctrl-v");
        auto reader = stub->ListenToNotifications(&listenCtx, lreq);
        framedag::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (notif.name() == "onVideoLayoutChange") {
                layoutEvents.fetch_add(1, std::memory_order_release);
                layoutCv.notify_all();
            }
        }
    });

    std::this_thread::sleep_for(50ms);

    // 4. Add two VP8 inputs via InternalServer
    NoopServerListener srvListener;
    framedag_base::InternalServer upstream("tcp", 0, 0, &srvListener);
    SimpleVideoSource src1, src2;
    upstream.addSource("vpub1", &src1);
    upstream.addSource("vpub2", &src2);

    for (const char* id : {"vin1", "vin2"}) {
        grpc::ClientContext ctx;
        framedag::AddInputRequest req;
        req.set_id(id);
        req.set_type("internal");
        req.mutable_media()->mutable_video()->set_codec("vp8");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->AddInput(&ctx, req, &reply).ok());
    }

    // 5. Verify onVideoLayoutChange notification received
    {
        std::unique_lock<std::mutex> lock(layoutMutex);
        EXPECT_TRUE(layoutCv.wait_for(lock, 2s, [&] {
            return layoutEvents.load(std::memory_order_acquire) >= 1;
        }));
    }

    // 6. Test GetRegion / SetPrimary / SetRegion
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("vin1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->GetRegion(&ctx, req, &reply).ok());
        EXPECT_EQ(reply.message(), "1");
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("vin2");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->SetPrimary(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("vin2");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->GetRegion(&ctx, req, &reply).ok());
        EXPECT_EQ(reply.message(), "1");
    }
    {
        grpc::ClientContext ctx;
        framedag::video_agent::RegionRequest req;
        req.set_streamid("vin1");
        req.set_regionid("1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->SetRegion(&ctx, req, &reply).ok());
    }

    // 7. Linkup both video inputs over real TCP
    for (const auto& [inId, pubId] : std::vector<std::pair<std::string, std::string>>{
             {"vin1", "vpub1"}, {"vin2", "vpub2"}}) {
        grpc::ClientContext ctx;
        framedag::LinkupRequest req;
        req.set_id(inId);
        auto* v = req.mutable_from()->mutable_video();
        v->set_id(pubId);
        v->set_ip("127.0.0.1");
        v->set_port(static_cast<int32_t>(upstream.getListeningPort()));
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->Linkup(&ctx, req, &reply).ok());
    }

    // 8. Generate 320x160 VP8 mixed output
    std::string outId;
    {
        grpc::ClientContext ctx;
        framedag::GenerateRequest req;
        auto* v = req.mutable_media()->mutable_video();
        v->mutable_format()->set_codec("vp8");
        v->mutable_parameters()->mutable_resolution()->set_width(320);
        v->mutable_parameters()->mutable_resolution()->set_height(160);
        v->mutable_parameters()->set_framerate(15);
        v->mutable_parameters()->set_keyframeinterval(1);
        framedag::GenerateReply reply;
        ASSERT_TRUE(stub->Generate(&ctx, req, &reply).ok());
        outId = reply.id();
        ASSERT_FALSE(outId.empty());
    }

    // 9. Connect downstream InternalClient and decode received VP8 mixed frame
    std::mutex decMutex;
    std::condition_variable decCv;
    std::shared_ptr<framedag_base::I420Buffer> decodedBuf;

    class DecSink final : public framedag_base::FrameDestination {
    public:
        DecSink(std::mutex& m, std::condition_variable& cv,
                std::shared_ptr<framedag_base::I420Buffer>& outBuf)
            : m_mutex(m), m_cv(cv), m_outBuf(outBuf) {}
        void onFrame(const framedag_base::Frame& frame) override
        {
            if (frame.format != framedag_base::FRAME_FORMAT_I420 || !frame.payload) {
                return;
            }
            const auto* raw = reinterpret_cast<const framedag_base::RawVideoFrame*>(frame.payload);
            if (!raw || !raw->buffer) {
                return;
            }
            std::scoped_lock lock(m_mutex);
            if (!m_outBuf) {
                m_outBuf = raw->buffer;
                m_cv.notify_all();
            }
        }
    private:
        std::mutex& m_mutex;
        std::condition_variable& m_cv;
        std::shared_ptr<framedag_base::I420Buffer>& m_outBuf;
    } decSink(decMutex, decCv, decodedBuf);

    framedag_base::FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(framedag_base::FRAME_FORMAT_VP8));
    decoder.addVideoDestination(&decSink);

    class Vp8Forwarder final : public framedag_base::FrameDestination {
    public:
        explicit Vp8Forwarder(framedag_base::FFmpegFrameDecoder& dec) : m_dec(dec) {}
        void onFrame(const framedag_base::Frame& f) override
        {
            if (f.format == framedag_base::FRAME_FORMAT_VP8) {
                m_dec.onFrame(f);
            }
        }
    private:
        framedag_base::FFmpegFrameDecoder& m_dec;
    } fwd(decoder);

    NoopClientListener cliListener;
    framedag_base::InternalClient downstream(
        outId, "tcp", "127.0.0.1", static_cast<unsigned int>(addrReply.port()), &cliListener);
    downstream.addVideoDestination(&fwd);

    std::this_thread::sleep_for(80ms);
    auto kf1 = encodeOneVp8(makeSolidI420(160, 160, 200), 0);
    auto kf2 = encodeOneVp8(makeSolidI420(160, 160, 50), 0);
    ASSERT_FALSE(kf1.empty());
    ASSERT_FALSE(kf2.empty());
    src1.push(kf1, 0, 160, 160);
    src2.push(kf2, 0, 160, 160);

    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id(outId);
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->ForceKeyFrame(&ctx, req, &reply).ok());
    }

    {
        std::unique_lock<std::mutex> lock(decMutex);
        ASSERT_TRUE(decCv.wait_for(lock, 5s, [&] {
            return decodedBuf != nullptr;
        }));
    }
    EXPECT_EQ(decodedBuf->width(), 320);
    EXPECT_EQ(decodedBuf->height(), 160);

    // 10. Teardown RPCs
    for (const char* id : {"vin1", "vin2"}) {
        grpc::ClientContext ctx;
        framedag::CutoffRequest creq;
        creq.set_id(id);
        framedag::SimpleReply reply;
        EXPECT_TRUE(stub->Cutoff(&ctx, creq, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::DegenerateRequest req;
        req.set_id(outId);
        framedag::SimpleReply reply;
        EXPECT_TRUE(stub->Degenerate(&ctx, req, &reply).ok());
    }
    for (const char* id : {"vin1", "vin2"}) {
        grpc::ClientContext ctx;
        framedag::RemoveInputRequest req;
        req.set_id(id);
        framedag::SimpleReply reply;
        EXPECT_TRUE(stub->RemoveInput(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::SimpleReply reply;
        EXPECT_TRUE(stub->Deinit(&ctx, framedag::Empty{}, &reply).ok());
    }

    downstream.removeVideoDestination(&fwd);
    decoder.removeVideoDestination(&decSink);
    listenCtx.TryCancel();
    listenThread.join();
    service.shutdown();
    server->Shutdown();
}

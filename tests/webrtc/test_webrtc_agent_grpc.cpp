// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <grpcpp/grpcpp.h>

#include "FFmpegFrameDecoder.h"
#include "FFmpegFrameEncoder.h"
#include "I420Buffer.h"
#include "InternalClient.h"
#include "InternalServer.h"
#include "WebRtcAgentService.h"
#include "WebRtcTransport.h"


using namespace std::chrono_literals;
using namespace framedag_webrtc;

namespace {

const char* kTestOfferSdp =
    "v=0\r\n"
    "o=- 4611731400430051336 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "a=group:BUNDLE 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=ice-ufrag:testufrag\r\n"
    "a=ice-pwd:testpassword1234567890123\r\n"
    "a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00\r\n"
    "a=setup:actpass\r\n"
    "a=mid:0\r\n"
    "a=extmap:1 urn:ietf:params:rtp-hdrext:sdes:mid\r\n"
    "a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
    "a=sendrecv\r\n"
    "a=rtcp-mux\r\n"
    "a=rtpmap:96 VP8/90000\r\n"
    "a=rtcp-fb:96 nack pli\r\n"
    "a=ssrc:777888 cname:tester\r\n";

class TestRelaySource final : public framedag_base::FrameSource {
public:
    void push(const framedag_base::Frame& frame) { deliverFrame(frame); }
};

class CapturingVideoDest final : public framedag_base::FrameDestination {
public:
    explicit CapturingVideoDest(TestRelaySource* source) : m_source(source) {}
    void onFrame(const framedag_base::Frame& frame) override
    {
        if (m_source && frame.payload && frame.length > 0) {
            ++frames;
            m_source->push(frame);
        }
    }
    TestRelaySource* m_source;
    std::atomic<int> frames{0};
};

class UpstreamListener final : public framedag_base::InternalServer::Listener {
public:
    void onConnected(const std::string& id) override
    {
        std::scoped_lock lock(mtx);
        connectedId = id;
        cv.notify_all();
    }
    void onDisconnected(const std::string&) override {}
    bool waitForConnection(std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() { return !connectedId.empty(); });
    }
    std::mutex mtx;
    std::condition_variable cv;
    std::string connectedId;
};

class DecodedVideoWaiter final : public framedag_base::FrameDestination {
public:
    void onFrame(const framedag_base::Frame& frame) override
    {
        if (frame.format != framedag_base::FRAME_FORMAT_I420 || !frame.payload) {
            return;
        }
        const auto* raw = reinterpret_cast<const framedag_base::RawVideoFrame*>(frame.payload);
        if (!raw || !raw->buffer) {
            return;
        }
        std::scoped_lock lock(mtx);
        ++count;
        width = raw->width();
        height = raw->height();
        cv.notify_all();
    }
    bool waitForFrame(std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() { return count >= 1; });
    }
    std::mutex mtx;
    std::condition_variable cv;
    int count = 0;
    int width = 0;
    int height = 0;
};

std::shared_ptr<framedag_base::I420Buffer> makeTestPattern(int width, int height, uint8_t seed)
{
    auto buf = framedag_base::I420Buffer::Create(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            buf->MutableDataY()[y * buf->StrideY() + x] =
                static_cast<uint8_t>((x + y + seed) & 0xFF);
        }
    }
    const int cw = buf->ChromaWidth();
    const int ch = buf->ChromaHeight();
    for (int y = 0; y < ch; ++y) {
        std::memset(buf->MutableDataU() + y * buf->StrideU(), 112, static_cast<size_t>(cw));
        std::memset(buf->MutableDataV() + y * buf->StrideV(), 144, static_cast<size_t>(cw));
    }
    return buf;
}

} // namespace

TEST(WebRtcAgentGrpcTest, FullRpcLifecycleAndNotifications) {
    WebRtcAgentConfig cfg;
    cfg.internalIp = "127.0.0.1";
    cfg.includeLoopback = true;

    WebRtcAgentService service(cfg);

    int selectedPort = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &selectedPort);
    builder.RegisterService(&service);
    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    ASSERT_NE(server, nullptr);
    ASSERT_GT(selectedPort, 0);

    auto channel = grpc::CreateChannel(
        "127.0.0.1:" + std::to_string(selectedPort), grpc::InsecureChannelCredentials());
    auto stub = framedag::webrtc_agent::WebRTCAgent::NewStub(channel);

    // 1. ListenToNotifications on background thread
    std::mutex mtx;
    std::condition_variable cv;
    bool gotAnswer = false;
    bool gotTrackAdded = false;
    grpc::ClientContext streamCtx;
    std::jthread readerThread([&]() {
        framedag::ListenRequest req;
        req.set_id("test-listener");
        auto reader = stub->ListenToNotifications(&streamCtx, req);
        framedag::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (notif.name() == "onTransportProgress") {
                framedag::webrtc_agent::TransportProgressData data;
                if (notif.data().UnpackTo(&data) && data.status().type() == "answer") {
                    std::scoped_lock lock(mtx);
                    gotAnswer = true;
                    cv.notify_all();
                }
            } else if (notif.name() == "onTrackUpdate") {
                framedag::webrtc_agent::TrackUpdateData data;
                if (notif.data().UnpackTo(&data) && data.type() == "TRACK_ADDED") {
                    std::scoped_lock lock(mtx);
                    gotTrackAdded = true;
                    cv.notify_all();
                }
            }
        }
    });

    std::this_thread::sleep_for(100ms);

    // 2. GetInternalAddress
    {
        grpc::ClientContext ctx;
        framedag::Empty req;
        framedag::AddressReply reply;
        ASSERT_TRUE(stub->GetInternalAddress(&ctx, req, &reply).ok());
        EXPECT_GT(reply.port(), 0);
    }

    // 3. CreateTransport
    {
        grpc::ClientContext ctx;
        framedag::webrtc_agent::TransportRequest req;
        req.set_id("tr-1");
        req.set_controller("conf-1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->CreateTransport(&ctx, req, &reply).ok());
    }

    // 4. ProcessSignaling (offer) -> expect answer + TRACK_ADDED notifications
    {
        grpc::ClientContext ctx;
        framedag::webrtc_agent::SignalingRequest req;
        req.set_id("tr-1");
        req.mutable_signaling()->set_type("offer");
        req.mutable_signaling()->set_sdp(kTestOfferSdp);
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->ProcessSignaling(&ctx, req, &reply).ok());
    }

    {
        std::unique_lock<std::mutex> lock(mtx);
        ASSERT_TRUE(cv.wait_for(lock, 5s, [&]() {
            return gotAnswer && gotTrackAdded;
        }));
    }

    // 5. Publish
    {
        grpc::ClientContext ctx;
        framedag::PublishRequest req;
        req.set_id("pub-1");
        req.set_type("webrtc");
        framedag::webrtc_agent::RequestOption opt;
        opt.set_transportid("tr-1");
        auto* t = opt.add_tracks();
        t->set_mid("0");
        t->set_type("video");
        req.mutable_option()->PackFrom(opt);
        framedag::PublishReply reply;
        ASSERT_TRUE(stub->Publish(&ctx, req, &reply).ok());
        EXPECT_EQ(reply.id(), "pub-1");
    }

    // 6. Subscribe
    {
        grpc::ClientContext ctx;
        framedag::SubscribeRequest req;
        req.set_id("sub-1");
        req.set_type("webrtc");
        framedag::webrtc_agent::RequestOption opt;
        opt.set_transportid("tr-1");
        auto* t = opt.add_tracks();
        t->set_mid("0");
        t->set_type("video");
        req.mutable_option()->PackFrom(opt);
        framedag::SubscribeReply reply;
        ASSERT_TRUE(stub->Subscribe(&ctx, req, &reply).ok());
        EXPECT_EQ(reply.id(), "sub-1");
    }

    // 7. Linkup
    {
        grpc::ClientContext ctx;
        framedag::LinkupRequest req;
        req.set_id("sub-1");
        req.mutable_from()->mutable_video()->set_id("pub-1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->Linkup(&ctx, req, &reply).ok());
    }

    // 8. SessionControl
    {
        grpc::ClientContext ctx;
        framedag::webrtc_agent::ControlRequest req;
        req.set_id("tr-1");
        req.add_tracks("0");
        req.set_direction("in");
        req.set_action("off");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->SessionControl(&ctx, req, &reply).ok());
    }

    // 9. Cutoff, Unsubscribe, Unpublish, DestroyTransport
    {
        grpc::ClientContext ctx;
        framedag::CutoffRequest req;
        req.set_id("sub-1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->Cutoff(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::UnsubscribeRequest req;
        req.set_id("sub-1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->Unsubscribe(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::UnpublishRequest req;
        req.set_id("pub-1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->Unpublish(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::IdRequest req;
        req.set_id("tr-1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->DestroyTransport(&ctx, req, &reply).ok());
    }

    streamCtx.TryCancel();
    service.shutdown();
    server->Shutdown();
    readerThread.join();
}

TEST(WebRtcAgentGrpcTest, DeferredSubscribeAndLinkupBeforeSignalingDeliverMedia) {
    WebRtcAgentConfig cfg;
    cfg.internalIp = "127.0.0.1";
    cfg.includeLoopback = true;

    WebRtcAgentService service(cfg);

    int selectedPort = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &selectedPort);
    builder.RegisterService(&service);
    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    ASSERT_NE(server, nullptr);
    ASSERT_GT(selectedPort, 0);

    auto channel = grpc::CreateChannel(
        "127.0.0.1:" + std::to_string(selectedPort), grpc::InsecureChannelCredentials());
    auto stub = framedag::webrtc_agent::WebRTCAgent::NewStub(channel);

    // Capture the SDP answer emitted asynchronously by the service.
    std::mutex signalMtx;
    std::condition_variable signalCv;
    std::string answerSdp;
    grpc::ClientContext streamCtx;
    std::jthread readerThread([&]() {
        framedag::ListenRequest req;
        req.set_id("deferred-listener");
        auto reader = stub->ListenToNotifications(&streamCtx, req);
        framedag::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (notif.name() != "onTransportProgress") {
                continue;
            }
            framedag::webrtc_agent::TransportProgressData data;
            if (!notif.data().UnpackTo(&data) || data.status().type() != "answer") {
                continue;
            }
            std::scoped_lock lock(signalMtx);
            answerSdp = data.status().sdp();
            signalCv.notify_all();
        }
    });
    std::this_thread::sleep_for(50ms);

    // Upstream media server that will be linked to the WHEP-like mediaSubscription.
    UpstreamListener upstreamListener;
    framedag_base::InternalServer upstream("tcp", 0, 0, &upstreamListener);
    TestRelaySource upstreamSource;
    ASSERT_TRUE(upstream.addSource("upstream-video", &upstreamSource));

    // 1. Create transport, subscribe, and linkup BEFORE remote SDP offer arrives.
    {
        grpc::ClientContext ctx;
        framedag::webrtc_agent::TransportRequest req;
        req.set_id("tr-deferred");
        req.set_controller("conf-1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->CreateTransport(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::SubscribeRequest req;
        req.set_id("sub-deferred");
        req.set_type("webrtc");
        framedag::webrtc_agent::RequestOption opt;
        opt.set_transportid("tr-deferred");
        auto* track = opt.add_tracks();
        track->set_mid("0");
        track->set_type("video");
        req.mutable_option()->PackFrom(opt);
        framedag::SubscribeReply reply;
        ASSERT_TRUE(stub->Subscribe(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::LinkupRequest req;
        req.set_id("sub-deferred");
        auto* video = req.mutable_from()->mutable_video();
        video->set_id("upstream-video");
        video->set_ip("127.0.0.1");
        video->set_port(static_cast<int32_t>(upstream.getListeningPort()));
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->Linkup(&ctx, req, &reply).ok());
    }

    // 2. Direct peer transport offers recvonly video to the service.
    std::mutex candMtx;
    std::vector<std::string> pendingCandidates;
    bool forwardCandidates = false;
    auto sendCandidate = [&](const std::string& cand) {
        grpc::ClientContext c;
        framedag::webrtc_agent::SignalingRequest sreq;
        sreq.set_id("tr-deferred");
        sreq.mutable_signaling()->set_type("candidate");
        sreq.mutable_signaling()->mutable_candidate()->set_candidate(cand);
        framedag::SimpleReply rep;
        (void)stub->ProcessSignaling(&c, sreq, &rep);
    };

    std::mutex readyMtx;
    std::condition_variable readyCv;
    bool peerReady = false;
    WebRtcTransport::Config peerCfg;
    peerCfg.transportId = "peer-deferred";
    peerCfg.includeLoopback = true;
    peerCfg.cert = DtlsCertificate::generate();
    WebRtcTransport::Callbacks peerCbs;
    peerCbs.onLocalCandidate = [&](const std::string& cand) {
        bool direct = false;
        {
            std::scoped_lock lock(candMtx);
            if (forwardCandidates) {
                direct = true;
            } else {
                pendingCandidates.push_back(cand);
            }
        }
        if (direct) {
            sendCandidate(cand);
        }
    };
    peerCbs.onTransportReady = [&]() {
        std::scoped_lock lock(readyMtx);
        peerReady = true;
        readyCv.notify_all();
    };

    WebRtcTransport peer(peerCfg, std::move(peerCbs));
    std::vector<LocalTrackOffer> peerTracks;
    peerTracks.push_back(LocalTrackOffer{
        MediaKind::Video, "0", "", MediaDirection::RecvOnly, 0, "peer-deferred", {}});
    const std::string offerSdp = peer.createOffer(peerTracks);
    ASSERT_FALSE(offerSdp.empty());

    {
        grpc::ClientContext ctx;
        framedag::webrtc_agent::SignalingRequest req;
        req.set_id("tr-deferred");
        req.mutable_signaling()->set_type("offer");
        req.mutable_signaling()->set_sdp(offerSdp);
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->ProcessSignaling(&ctx, req, &reply).ok());
    }
    std::string answer;
    {
        std::unique_lock<std::mutex> lock(signalMtx);
        ASSERT_TRUE(signalCv.wait_for(lock, 5s, [&]() { return !answerSdp.empty(); }));
        answer = answerSdp;
    }

    // Forward peer candidates after the service transport has been created.
    std::vector<std::string> batch;
    {
        std::scoped_lock lock(candMtx);
        forwardCandidates = true;
        batch.swap(pendingCandidates);
    }
    for (const auto& cand : batch) {
        sendCandidate(cand);
    }

    ASSERT_TRUE(peer.processSignalingAnswer(answer));
    {
        std::unique_lock<std::mutex> lock(readyMtx);
        ASSERT_TRUE(readyCv.wait_for(lock, 5s, [&]() { return peerReady; }));
    }
    ASSERT_TRUE(upstreamListener.waitForConnection(5s));

    // 3. Push real VP8 frames through the linked upstream source and decode at peer.
    framedag_base::FrameSource* inbound = peer.getInboundTrackSource("0");
    ASSERT_NE(inbound, nullptr);
    framedag_base::FFmpegFrameDecoder decoder;
    ASSERT_TRUE(decoder.init(framedag_base::FRAME_FORMAT_VP8));
    DecodedVideoWaiter waiter;
    inbound->addVideoDestination(&decoder);
    decoder.addVideoDestination(&waiter);

    CapturingVideoDest capture(&upstreamSource);
    framedag_base::FFmpegFrameEncoder encoder(framedag_base::FRAME_FORMAT_VP8);
    const int32_t streamId = encoder.generateStream(320, 240, 30, 500, 1, &capture);
    ASSERT_GT(streamId, 0);
    for (int i = 0; i < 10; ++i) {
        auto buf = makeTestPattern(320, 240, static_cast<uint8_t>(i * 17));
        framedag_base::RawVideoFrame raw{buf, static_cast<uint32_t>(i * 3000 + 90000)};
        framedag_base::Frame frame{};
        frame.format = framedag_base::FRAME_FORMAT_I420;
        frame.payload = reinterpret_cast<uint8_t*>(&raw);
        frame.timeStamp = raw.timestamp;
        frame.additionalInfo.video.width = 320;
        frame.additionalInfo.video.height = 240;
        encoder.onFrame(frame);
        std::this_thread::sleep_for(15ms);
    }

    ASSERT_TRUE(waiter.waitForFrame(5s));
    EXPECT_EQ(waiter.width, 320);
    EXPECT_EQ(waiter.height, 240);
    EXPECT_GT(capture.frames.load(), 0);

    encoder.degenerateStream(streamId);
    inbound->removeVideoDestination(&decoder);
    upstream.removeSource("upstream-video");
    peer.close();

    streamCtx.TryCancel();
    service.shutdown();
    server->Shutdown();
    readerThread.join();
}

TEST(WebRtcAgentGrpcTest, DeferredPublishBeforeSignalingDeliversMediaToInternalServer) {
    WebRtcAgentConfig cfg;
    cfg.internalIp = "127.0.0.1";
    cfg.includeLoopback = true;

    WebRtcAgentService service(cfg);

    int selectedPort = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &selectedPort);
    builder.RegisterService(&service);
    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    ASSERT_NE(server, nullptr);
    ASSERT_GT(selectedPort, 0);

    auto channel = grpc::CreateChannel(
        "127.0.0.1:" + std::to_string(selectedPort), grpc::InsecureChannelCredentials());
    auto stub = framedag::webrtc_agent::WebRTCAgent::NewStub(channel);

    std::mutex signalMtx;
    std::condition_variable signalCv;
    std::string answerSdp;
    grpc::ClientContext streamCtx;
    std::jthread readerThread([&]() {
        framedag::ListenRequest req;
        req.set_id("publish-listener");
        auto reader = stub->ListenToNotifications(&streamCtx, req);
        framedag::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (notif.name() != "onTransportProgress") {
                continue;
            }
            framedag::webrtc_agent::TransportProgressData data;
            if (!notif.data().UnpackTo(&data) || data.status().type() != "answer") {
                continue;
            }
            std::scoped_lock lock(signalMtx);
            answerSdp = data.status().sdp();
            signalCv.notify_all();
        }
    });
    std::this_thread::sleep_for(50ms);

    int32_t internalPort = 0;
    {
        grpc::ClientContext ctx;
        framedag::Empty req;
        framedag::AddressReply reply;
        ASSERT_TRUE(stub->GetInternalAddress(&ctx, req, &reply).ok());
        internalPort = reply.port();
        ASSERT_GT(internalPort, 0);
    }

    // 1. Create transport and publish BEFORE remote offer arrives.
    {
        grpc::ClientContext ctx;
        framedag::webrtc_agent::TransportRequest req;
        req.set_id("tr-pub-deferred");
        req.set_controller("conf-1");
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->CreateTransport(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::PublishRequest req;
        req.set_id("pub-deferred");
        req.set_type("webrtc");
        framedag::webrtc_agent::RequestOption opt;
        opt.set_transportid("tr-pub-deferred");
        auto* track = opt.add_tracks();
        track->set_mid("0");
        track->set_type("video");
        req.mutable_option()->PackFrom(opt);
        framedag::PublishReply reply;
        ASSERT_TRUE(stub->Publish(&ctx, req, &reply).ok());
        EXPECT_EQ(reply.id(), "pub-deferred");
    }

    // 2. Peer offers sendonly video to the service.
    std::mutex candMtx;
    std::vector<std::string> pendingCandidates;
    bool forwardCandidates = false;
    auto sendCandidate = [&](const std::string& cand) {
        grpc::ClientContext c;
        framedag::webrtc_agent::SignalingRequest sreq;
        sreq.set_id("tr-pub-deferred");
        sreq.mutable_signaling()->set_type("candidate");
        sreq.mutable_signaling()->mutable_candidate()->set_candidate(cand);
        framedag::SimpleReply rep;
        (void)stub->ProcessSignaling(&c, sreq, &rep);
    };

    std::mutex readyMtx;
    std::condition_variable readyCv;
    bool peerReady = false;
    WebRtcTransport::Config peerCfg;
    peerCfg.transportId = "peer-pub-deferred";
    peerCfg.includeLoopback = true;
    peerCfg.cert = DtlsCertificate::generate();
    WebRtcTransport::Callbacks peerCbs;
    peerCbs.onLocalCandidate = [&](const std::string& cand) {
        bool direct = false;
        {
            std::scoped_lock lock(candMtx);
            if (forwardCandidates) {
                direct = true;
            } else {
                pendingCandidates.push_back(cand);
            }
        }
        if (direct) {
            sendCandidate(cand);
        }
    };
    peerCbs.onTransportReady = [&]() {
        std::scoped_lock lock(readyMtx);
        peerReady = true;
        readyCv.notify_all();
    };

    WebRtcTransport peer(peerCfg, std::move(peerCbs));
    std::vector<LocalTrackOffer> peerTracks;
    peerTracks.push_back(LocalTrackOffer{
        MediaKind::Video, "0", "", MediaDirection::SendOnly, 0, "peer-pub-deferred", {}});
    const std::string offerSdp = peer.createOffer(peerTracks);
    ASSERT_FALSE(offerSdp.empty());

    {
        grpc::ClientContext ctx;
        framedag::webrtc_agent::SignalingRequest req;
        req.set_id("tr-pub-deferred");
        req.mutable_signaling()->set_type("offer");
        req.mutable_signaling()->set_sdp(offerSdp);
        framedag::SimpleReply reply;
        ASSERT_TRUE(stub->ProcessSignaling(&ctx, req, &reply).ok());
    }
    std::string answer;
    {
        std::unique_lock<std::mutex> lock(signalMtx);
        ASSERT_TRUE(signalCv.wait_for(lock, 5s, [&]() { return !answerSdp.empty(); }));
        answer = answerSdp;
    }

    std::vector<std::string> batch;
    {
        std::scoped_lock lock(candMtx);
        forwardCandidates = true;
        batch.swap(pendingCandidates);
    }
    for (const auto& cand : batch) {
        sendCandidate(cand);
    }

    ASSERT_TRUE(peer.processSignalingAnswer(answer));
    {
        std::unique_lock<std::mutex> lock(readyMtx);
        ASSERT_TRUE(readyCv.wait_for(lock, 5s, [&]() { return peerReady; }));
    }

    // 3. Connect an internal client to the published stream after signaling.
    struct CountingClientListener final : public framedag_base::InternalClient::Listener {
        void onConnected() override
        {
            std::scoped_lock lock(mtx);
            connected = true;
            cv.notify_all();
        }
        void onDisconnected() override {}
        bool waitForConnected(std::chrono::milliseconds timeout)
        {
            std::unique_lock<std::mutex> lock(mtx);
            return cv.wait_for(lock, timeout, [&]() { return connected; });
        }
        std::mutex mtx;
        std::condition_variable cv;
        bool connected = false;
    } clientListener;

    struct CountingVideoSink final : public framedag_base::FrameDestination {
        void onFrame(const framedag_base::Frame& frame) override
        {
            if (!frame.payload || frame.length == 0) {
                return;
            }
            std::scoped_lock lock(mtx);
            ++count;
            lastFormat = frame.format;
            cv.notify_all();
        }
        bool waitForFrame(std::chrono::milliseconds timeout)
        {
            std::unique_lock<std::mutex> lock(mtx);
            return cv.wait_for(lock, timeout, [&]() { return count >= 1; });
        }
        std::mutex mtx;
        std::condition_variable cv;
        int count = 0;
        framedag_base::FrameFormat lastFormat = framedag_base::FRAME_FORMAT_UNKNOWN;
    } sink;

    framedag_base::InternalClient internalClient(
        "pub-deferred", "tcp", "127.0.0.1", static_cast<unsigned int>(internalPort),
        &clientListener);
    internalClient.addVideoDestination(&sink);
    ASSERT_TRUE(clientListener.waitForConnected(5s));

    framedag_base::FrameDestination* outbound = peer.getOutboundTrackDest("0");
    ASSERT_NE(outbound, nullptr);
    framedag_base::FFmpegFrameEncoder encoder(framedag_base::FRAME_FORMAT_VP8);
    const int32_t streamId = encoder.generateStream(320, 240, 30, 500, 1, outbound);
    ASSERT_GT(streamId, 0);
    for (int i = 0; i < 10; ++i) {
        auto buf = makeTestPattern(320, 240, static_cast<uint8_t>(i * 19));
        framedag_base::RawVideoFrame raw{buf, static_cast<uint32_t>(i * 3000 + 90000)};
        framedag_base::Frame frame{};
        frame.format = framedag_base::FRAME_FORMAT_I420;
        frame.payload = reinterpret_cast<uint8_t*>(&raw);
        frame.timeStamp = raw.timestamp;
        frame.additionalInfo.video.width = 320;
        frame.additionalInfo.video.height = 240;
        encoder.onFrame(frame);
        std::this_thread::sleep_for(15ms);
    }

    ASSERT_TRUE(sink.waitForFrame(5s));
    EXPECT_EQ(sink.lastFormat, framedag_base::FRAME_FORMAT_VP8);

    encoder.degenerateStream(streamId);
    internalClient.removeVideoDestination(&sink);
    peer.close();

    streamCtx.TryCancel();
    service.shutdown();
    server->Shutdown();
    readerThread.join();
}

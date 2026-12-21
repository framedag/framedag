#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <grpcpp/grpcpp.h>

#include "WebRtcAgentService.h"

using namespace owt_webrtc;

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
    auto stub = owt::webrtc_agent::WebRTCAgent::NewStub(channel);

    // 1. ListenToNotifications on background thread
    std::mutex mtx;
    std::condition_variable cv;
    bool gotAnswer = false;
    bool gotTrackAdded = false;
    grpc::ClientContext streamCtx;
    std::thread readerThread([&]() {
        owt::ListenRequest req;
        req.set_id("test-listener");
        auto reader = stub->ListenToNotifications(&streamCtx, req);
        owt::ProgressNotification notif;
        while (reader->Read(&notif)) {
            if (notif.name() == "onTransportProgress") {
                owt::webrtc_agent::TransportProgressData data;
                if (notif.data().UnpackTo(&data) && data.status().type() == "answer") {
                    std::lock_guard<std::mutex> lock(mtx);
                    gotAnswer = true;
                    cv.notify_all();
                }
            } else if (notif.name() == "onTrackUpdate") {
                owt::webrtc_agent::TrackUpdateData data;
                if (notif.data().UnpackTo(&data) && data.type() == "TRACK_ADDED") {
                    std::lock_guard<std::mutex> lock(mtx);
                    gotTrackAdded = true;
                    cv.notify_all();
                }
            }
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // 2. GetInternalAddress
    {
        grpc::ClientContext ctx;
        owt::Empty req;
        owt::AddressReply reply;
        ASSERT_TRUE(stub->GetInternalAddress(&ctx, req, &reply).ok());
        EXPECT_GT(reply.port(), 0);
    }

    // 3. CreateTransport
    {
        grpc::ClientContext ctx;
        owt::webrtc_agent::TransportRequest req;
        req.set_id("tr-1");
        req.set_controller("conf-1");
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->CreateTransport(&ctx, req, &reply).ok());
    }

    // 4. ProcessSignaling (offer) -> expect answer + TRACK_ADDED notifications
    {
        grpc::ClientContext ctx;
        owt::webrtc_agent::SignalingRequest req;
        req.set_id("tr-1");
        req.mutable_signaling()->set_type("offer");
        req.mutable_signaling()->set_sdp(kTestOfferSdp);
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->ProcessSignaling(&ctx, req, &reply).ok());
    }

    {
        std::unique_lock<std::mutex> lock(mtx);
        ASSERT_TRUE(cv.wait_for(lock, std::chrono::seconds(5), [&]() {
            return gotAnswer && gotTrackAdded;
        }));
    }

    // 5. Publish
    {
        grpc::ClientContext ctx;
        owt::PublishRequest req;
        req.set_id("pub-1");
        req.set_type("webrtc");
        owt::webrtc_agent::RequestOption opt;
        opt.set_transportid("tr-1");
        auto* t = opt.add_tracks();
        t->set_mid("0");
        t->set_type("video");
        req.mutable_option()->PackFrom(opt);
        owt::PublishReply reply;
        ASSERT_TRUE(stub->Publish(&ctx, req, &reply).ok());
        EXPECT_EQ(reply.id(), "pub-1");
    }

    // 6. Subscribe
    {
        grpc::ClientContext ctx;
        owt::SubscribeRequest req;
        req.set_id("sub-1");
        req.set_type("webrtc");
        owt::webrtc_agent::RequestOption opt;
        opt.set_transportid("tr-1");
        auto* t = opt.add_tracks();
        t->set_mid("0");
        t->set_type("video");
        req.mutable_option()->PackFrom(opt);
        owt::SubscribeReply reply;
        ASSERT_TRUE(stub->Subscribe(&ctx, req, &reply).ok());
        EXPECT_EQ(reply.id(), "sub-1");
    }

    // 7. Linkup
    {
        grpc::ClientContext ctx;
        owt::LinkupRequest req;
        req.set_id("sub-1");
        req.mutable_from()->mutable_video()->set_id("pub-1");
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->Linkup(&ctx, req, &reply).ok());
    }

    // 8. SessionControl
    {
        grpc::ClientContext ctx;
        owt::webrtc_agent::ControlRequest req;
        req.set_id("tr-1");
        req.add_tracks("0");
        req.set_direction("in");
        req.set_action("off");
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->SessionControl(&ctx, req, &reply).ok());
    }

    // 9. Cutoff, Unsubscribe, Unpublish, DestroyTransport
    {
        grpc::ClientContext ctx;
        owt::CutoffRequest req;
        req.set_id("sub-1");
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->Cutoff(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        owt::UnsubscribeRequest req;
        req.set_id("sub-1");
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->Unsubscribe(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        owt::UnpublishRequest req;
        req.set_id("pub-1");
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->Unpublish(&ctx, req, &reply).ok());
    }
    {
        grpc::ClientContext ctx;
        owt::IdRequest req;
        req.set_id("tr-1");
        owt::SimpleReply reply;
        ASSERT_TRUE(stub->DestroyTransport(&ctx, req, &reply).ok());
    }

    streamCtx.TryCancel();
    service.shutdown();
    server->Shutdown();
    readerThread.join();
}

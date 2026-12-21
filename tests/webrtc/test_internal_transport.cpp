#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "InternalClient.h"
#include "InternalServer.h"

using namespace owt_base;

namespace {

class MockSource : public FrameSource {
public:
    void push(const Frame& f) { deliverFrame(f); }
    void onFeedback(const FeedbackMsg& msg) override {
        std::lock_guard<std::mutex> lock(mtx);
        feedbackCmds.push_back(msg.cmd);
        cv.notify_all();
    }
    bool waitForFeedback(FeedbackCmd cmd, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() {
            for (auto c : feedbackCmds) {
                if (c == cmd) return true;
            }
            return false;
        });
    }
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<FeedbackCmd> feedbackCmds;
};

class MockDest : public FrameDestination {
public:
    void onFrame(const Frame& f) override {
        std::lock_guard<std::mutex> lock(mtx);
        received.assign(f.payload, f.payload + f.length);
        receivedFormat = f.format;
        receivedTs = f.timeStamp;
        cv.notify_all();
    }
    bool waitForFrame(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() { return !received.empty(); });
    }
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<uint8_t> received;
    FrameFormat receivedFormat = FRAME_FORMAT_UNKNOWN;
    uint32_t receivedTs = 0;
};

class ServerListener : public InternalServer::Listener {
public:
    void onConnected(const std::string& id) override {
        std::lock_guard<std::mutex> lock(mtx);
        connectedId = id;
        cv.notify_all();
    }
    void onDisconnected(const std::string&) override {}
    bool waitForConnected(const std::string& id, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() { return connectedId == id; });
    }
    std::mutex mtx;
    std::condition_variable cv;
    std::string connectedId;
};

} // namespace

TEST(InternalTransportTest, LoopbackFrameAndFeedback) {
    ServerListener listener;
    InternalServer server("tcp", 0, 0, &listener);
    const unsigned int port = server.getListeningPort();
    ASSERT_GT(port, 0u);

    MockSource src;
    ASSERT_TRUE(server.addSource("stream-123", &src));

    InternalClient client("stream-123", "tcp", "127.0.0.1", port, nullptr);
    MockDest dest;
    client.addVideoDestination(&dest);

    ASSERT_TRUE(listener.waitForConnected("stream-123", std::chrono::seconds(5)));

    std::vector<uint8_t> payload = {10, 20, 30, 40, 50, 60, 70, 80};
    Frame vf{};
    vf.format = FRAME_FORMAT_VP8;
    vf.payload = payload.data();
    vf.length = static_cast<uint32_t>(payload.size());
    vf.timeStamp = 90000;
    vf.additionalInfo.video.width = 320;
    vf.additionalInfo.video.height = 240;
    vf.additionalInfo.video.isKeyFrame = true;
    src.push(vf);

    ASSERT_TRUE(dest.waitForFrame(std::chrono::seconds(5)));
    EXPECT_EQ(dest.receivedFormat, FRAME_FORMAT_VP8);
    EXPECT_EQ(dest.receivedTs, 90000u);
    EXPECT_EQ(dest.received, payload);

    FeedbackMsg fb(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
    client.onFeedback(fb);
    EXPECT_TRUE(src.waitForFeedback(REQUEST_KEY_FRAME, std::chrono::seconds(5)));

    server.removeSource("stream-123");
}

TEST(InternalTransportTest, TlsLoopbackFrameAndFeedback) {
    const std::string certPath = "/tmp/owt_test_internal_tls_cert.pem";
    const std::string keyPath = "/tmp/owt_test_internal_tls_key.pem";
    const std::string cmd =
        "openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj \"/CN=localhost\" "
        "-keyout \"" + keyPath + "\" -out \"" + certPath + "\" >/dev/null 2>&1";
    ASSERT_EQ(std::system(cmd.c_str()), 0);

    {
        ServerListener listener;
        InternalServer server("tcp", 0, 0, &listener, certPath, keyPath);
        const unsigned int port = server.getListeningPort();
        ASSERT_GT(port, 0u);

        MockSource src;
        ASSERT_TRUE(server.addSource("stream-tls-1", &src));

        InternalClient client("stream-tls-1", "tcp", "127.0.0.1", port, nullptr, /*useTls=*/true);
        MockDest dest;
        client.addVideoDestination(&dest);

        ASSERT_TRUE(listener.waitForConnected("stream-tls-1", std::chrono::seconds(5)));

        std::vector<uint8_t> payload = {0xDE, 0xAD, 0xBE, 0xEF, 1, 2, 3, 4, 5, 6};
        Frame vf{};
        vf.format = FRAME_FORMAT_H265;
        vf.payload = payload.data();
        vf.length = static_cast<uint32_t>(payload.size());
        vf.timeStamp = 180000;
        vf.additionalInfo.video.width = 640;
        vf.additionalInfo.video.height = 360;
        vf.additionalInfo.video.isKeyFrame = true;
        src.push(vf);

        ASSERT_TRUE(dest.waitForFrame(std::chrono::seconds(5)));
        EXPECT_EQ(dest.receivedFormat, FRAME_FORMAT_H265);
        EXPECT_EQ(dest.receivedTs, 180000u);
        EXPECT_EQ(dest.received, payload);

        FeedbackMsg fb(VIDEO_FEEDBACK, REQUEST_KEY_FRAME);
        client.onFeedback(fb);
        EXPECT_TRUE(src.waitForFeedback(REQUEST_KEY_FRAME, std::chrono::seconds(5)));

        server.removeSource("stream-tls-1");
    }

    std::remove(certPath.c_str());
    std::remove(keyPath.c_str());
}


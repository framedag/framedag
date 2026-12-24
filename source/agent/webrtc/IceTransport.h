// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_WEBRTC_ICE_TRANSPORT_H_
#define FRAMEDAG_WEBRTC_ICE_TRANSPORT_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <nice/agent.h>

#include <logger.h>

namespace framedag_webrtc {

enum class IceState {
    Disconnected,
    Gathering,
    Connecting,
    Connected,
    Ready,
    Failed,
};

class IceTransport {
    DECLARE_LOGGER();

public:
    struct Config {
        bool controlling = false;
        uint16_t minPort = 0;
        uint16_t maxPort = 0;
        std::string stunServer;
        uint16_t stunPort = 0;
        std::string turnServer;
        uint16_t turnPort = 0;
        std::string turnUsername;
        std::string turnPassword;
        std::string turnTransport = "udp"; // "udp", "tcp", or "tls"
        bool includeLoopback = false;
        std::vector<std::string> networkInterfaces;
    };

    struct Callbacks {
        std::function<void(const std::string& candidateSdp)> onLocalCandidate;
        std::function<void()> onGatheringDone;
        std::function<void(IceState state)> onStateChanged;
        std::function<void(std::span<const uint8_t> data)> onDataReceived;
    };

    IceTransport(Config config, Callbacks callbacks);
    ~IceTransport();

    IceTransport(const IceTransport&) = delete;
    IceTransport& operator=(const IceTransport&) = delete;
    IceTransport(IceTransport&&) = delete;
    IceTransport& operator=(IceTransport&&) = delete;

    bool start();
    void close();

    std::string getLocalUfrag() const;
    std::string getLocalPwd() const;
    bool setRemoteCredentials(const std::string& ufrag, const std::string& pwd);
    bool addRemoteCandidate(std::string_view candidateSdp);
    int sendPacket(std::span<const uint8_t> data);
    [[nodiscard]] IceState state() const noexcept { return m_state.load(std::memory_order_acquire); }

private:
    static void onNewCandidateFull(NiceAgent* agent,
                                   NiceCandidate* candidate,
                                   gpointer userData);
    static void onGatheringDone(NiceAgent* agent,
                                guint streamId,
                                gpointer userData);
    static void onComponentStateChanged(NiceAgent* agent,
                                        guint streamId,
                                        guint componentId,
                                        NiceComponentState state,
                                        gpointer userData);
    static void onRecv(NiceAgent* agent,
                       guint streamId,
                       guint componentId,
                       guint len,
                       gchar* buf,
                       gpointer userData);

    void emitCandidate(std::string_view candidateSdp);
    void handleGatheringDone();
    void handleStateChanged(NiceComponentState niceState);
    void handleRecv(std::span<const uint8_t> data);

    Config m_config;
    Callbacks m_callbacks;

    mutable std::mutex m_mutex;
    std::mutex m_candMutex;
    NiceAgent* m_agent = nullptr;
    guint m_streamId = 0;
    std::string m_localUfrag;
    std::string m_localPwd;
    std::unordered_set<std::string> m_emittedCandidates;
    std::atomic<bool> m_alive{false};
    std::atomic<IceState> m_state{IceState::Disconnected};
};

} // namespace framedag_webrtc

#endif // FRAMEDAG_WEBRTC_ICE_TRANSPORT_H_

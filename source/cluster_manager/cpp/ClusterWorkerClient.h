// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_CLUSTER_WORKER_CLIENT_H_
#define OWT_CLUSTER_WORKER_CLIENT_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <grpcpp/grpcpp.h>

#include <logger.h>

#include "cluster_manager.grpc.pb.h"

namespace owt_cluster {

class ClusterWorkerClient {
    DECLARE_LOGGER();

public:
    struct Config {
        std::string clusterManagerAddress;
        std::string workerId;
        std::string purpose;
        std::string ip = "127.0.0.1";
        int grpcPort = 0;
        int port = 0;
        bool ssl = false;
        double maxLoad = 1.0;
        int heartbeatIntervalMs = 800;
        std::function<double()> loadProvider;
    };

    explicit ClusterWorkerClient(Config config);
    ~ClusterWorkerClient();

    ClusterWorkerClient(const ClusterWorkerClient&) = delete;
    ClusterWorkerClient& operator=(const ClusterWorkerClient&) = delete;
    ClusterWorkerClient(ClusterWorkerClient&&) = delete;
    ClusterWorkerClient& operator=(ClusterWorkerClient&&) = delete;

    bool start(std::string* errorOut = nullptr);
    void stop();

    [[nodiscard]] bool isJoined() const noexcept { return m_joined.load(std::memory_order_acquire); }
    [[nodiscard]] uint64_t rejoinCount() const noexcept { return m_rejoinCount.load(std::memory_order_acquire); }

private:
    bool sendJoin(std::string* errorOut);
    bool sendKeepAlive();
    void sendReportLoad(double load);
    void sendQuit();
    void heartbeatLoop();

    Config m_config;
    std::shared_ptr<grpc::Channel> m_channel;
    std::unique_ptr<owt::cluster_manager::ClusterManager::Stub> m_stub;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_joined{false};
    std::atomic<uint64_t> m_rejoinCount{0};
    std::mutex m_cvMutex;
    std::condition_variable m_cv;
    std::jthread m_heartbeatThread;
};

} // namespace owt_cluster

#endif // OWT_CLUSTER_WORKER_CLIENT_H_

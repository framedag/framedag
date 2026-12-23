// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include <grpcpp/grpcpp.h>

#include <CliParse.h>
#include <Metrics.h>

#include "ClusterManagerConfig.h"
#include "ClusterManagerService.h"

namespace {

using namespace std::chrono_literals;

std::atomic<bool> g_stopRequested{false};

void handleSignal(int /*sig*/)
{
    g_stopRequested.store(true, std::memory_order_release);
}

void printUsage(const char* prog)
{
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --config <path>          Path to cluster_manager.toml\n"
              << "  --ip <ip>                gRPC listen IP (default: 127.0.0.1)\n"
              << "  --grpc-port <port>       gRPC listen port (default: 10080)\n"
              << "  --check-alive-ms <ms>    Heartbeat check period in ms (default: 1000)\n"
              << "  --metrics-port <port>    Optional Prometheus HTTP metrics port (default: 0)\n"
              << "  --help                   Show this help message\n";
}

} // namespace

int main(int argc, char** argv)
{
    framedag_cluster::ClusterManagerConfig cfg;
    uint16_t metricsPort = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            cfg = framedag_cluster::ClusterManagerConfig::loadFromToml(argv[++i]);
        } else if (arg == "--ip" && i + 1 < argc) {
            cfg.grpcIp = argv[++i];
        } else if (arg == "--grpc-port" && i + 1 < argc) {
            cfg.grpcPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(cfg.grpcPort);
        } else if (arg == "--check-alive-ms" && i + 1 < argc) {
            cfg.checkAlivePeriodMs = framedag_common::parseNumber<int>(argv[++i]).value_or(cfg.checkAlivePeriodMs);
        } else if (arg == "--metrics-port" && i + 1 < argc) {
            metricsPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(0);
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    const std::string serverAddress = cfg.grpcIp + ":" + std::to_string(cfg.grpcPort);
    framedag_cluster::ClusterManagerService service(cfg);

    grpc::ServerBuilder builder;
    builder.AddListeningPort(serverAddress, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);

    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    if (!server) {
        std::cerr << "Failed to start ClusterManager gRPC server on " << serverAddress << "\n";
        return 1;
    }

    std::unique_ptr<framedag_base::MetricsHttpServer> metricsServer;
    if (metricsPort > 0) {
        metricsServer = std::make_unique<framedag_base::MetricsHttpServer>(cfg.grpcIp, metricsPort);
        metricsServer->start();
    }

    std::cout << "framedag_cluster_manager listening on " << serverAddress << '\n';
    while (!g_stopRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(100ms);
    }

    if (metricsServer) metricsServer->stop();
    service.shutdown();
    server->Shutdown();
    return 0;
}

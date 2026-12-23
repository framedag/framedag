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

#include <ClusterWorkerClient.h>
#include <CliParse.h>
#include <Metrics.h>

#include "RecordingAgentService.h"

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
              << "  --ip <ip>             gRPC listen IP (default: 127.0.0.1)\n"
              << "  --port <port>         gRPC listen port (default: 50055)\n"
              << "  --grpc-port <port>    Alias for --port\n"
              << "  --output-dir <dir>    Default recordings directory (default: /tmp/framedag_recordings)\n"
              << "  --tls-ca <path>       Optional CA cert for InternalClient TLS\n"
              << "  --cluster <addr>      ClusterManager gRPC address (ip:port)\n"
              << "  --worker-id <id>      Worker ID for cluster registration\n"
              << "  --metrics-port <port> Optional Prometheus HTTP metrics port (default: 0)\n"
              << "  --help                Show this help message\n";
}

} // namespace

int main(int argc, char** argv)
{
    framedag_recording::RecordingAgentConfig cfg;
    std::string clusterAddr;
    std::string workerId = "recording-1";
    uint16_t metricsPort = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--ip" && i + 1 < argc) {
            cfg.grpcIp = argv[++i];
        } else if ((arg == "--port" || arg == "--grpc-port") && i + 1 < argc) {
            cfg.grpcPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(cfg.grpcPort);
        } else if (arg == "--output-dir" && i + 1 < argc) {
            cfg.defaultOutputDir = argv[++i];
        } else if (arg == "--tls-ca" && i + 1 < argc) {
            cfg.defaultTlsCaFile = argv[++i];
        } else if (arg == "--cluster" && i + 1 < argc) {
            clusterAddr = argv[++i];
        } else if (arg == "--worker-id" && i + 1 < argc) {
            workerId = argv[++i];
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
    framedag_recording::RecordingAgentService service(cfg);

    grpc::ServerBuilder builder;
    builder.AddListeningPort(serverAddress, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);

    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    if (!server) {
        std::cerr << "Failed to start Recording Agent gRPC server on " << serverAddress << "\n";
        return 1;
    }

    std::unique_ptr<framedag_base::MetricsHttpServer> metricsServer;
    if (metricsPort > 0) {
        metricsServer = std::make_unique<framedag_base::MetricsHttpServer>(cfg.grpcIp, metricsPort);
        metricsServer->start();
    }

    std::unique_ptr<framedag_cluster::ClusterWorkerClient> workerClient;
    if (!clusterAddr.empty()) {
        framedag_cluster::ClusterWorkerClient::Config wc;
        wc.clusterManagerAddress = clusterAddr;
        wc.workerId = workerId;
        wc.purpose = "recording";
        wc.ip = cfg.grpcIp;
        wc.grpcPort = cfg.grpcPort;
        workerClient = std::make_unique<framedag_cluster::ClusterWorkerClient>(std::move(wc));
        workerClient->start();
    }

    std::cout << "framedag_recording_agent listening on " << serverAddress << '\n';
    while (!g_stopRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(100ms);
    }

    if (workerClient) workerClient->stop();
    if (metricsServer) metricsServer->stop();
    service.shutdown();
    server->Shutdown();
    return 0;
}

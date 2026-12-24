// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include <grpcpp/grpcpp.h>

#include <ClusterWorkerClient.h>
#include <CliParse.h>
#include <Metrics.h>

#include "WebRtcAgentConfig.h"
#include "WebRtcAgentService.h"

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
              << "  --config <path>          Path to agent.toml configuration file\n"
              << "  --ip <ip>                gRPC listen IP (default: 127.0.0.1)\n"
              << "  --grpc-port <port>       gRPC listen port (default: 50051)\n"
              << "  --cluster <addr>         ClusterManager gRPC address (ip:port)\n"
              << "  --worker-id <id>         Worker ID for cluster registration\n"
              << "  --metrics-port <port>    Optional Prometheus HTTP metrics port (default: 0)\n"
              << "  --min-port <port>        WebRTC ICE min port (default: 0)\n"
              << "  --max-port <port>        WebRTC ICE max port (default: 0)\n"
              << "  --stun-server <host>     STUN server hostname/IP\n"
              << "  --stun-port <port>       STUN server port\n"
              << "  --turn-server <host>     TURN server hostname/IP\n"
              << "  --turn-port <port>       TURN server port\n"
              << "  --turn-user <username>   TURN username\n"
              << "  --turn-pass <password>   TURN password\n"
              << "  --turn-transport <proto> TURN transport: udp|tcp|tls (default: udp)\n"
              << "  --loopback               Include 127.0.0.1 loopback ICE candidate\n"
              << "  --help                   Show this help message\n";
}

} // namespace

int main(int argc, char** argv)
{
    framedag_webrtc::WebRtcAgentConfig cfg;
    std::string clusterAddr;
    std::string workerId = "webrtc-1";
    uint16_t metricsPort = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            cfg = framedag_webrtc::WebRtcAgentConfig::loadFromToml(argv[++i]);
        } else if (arg == "--ip" && i + 1 < argc) {
            cfg.listenIp = argv[++i];
        } else if (arg == "--grpc-port" && i + 1 < argc) {
            cfg.grpcPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(cfg.grpcPort);
        } else if (arg == "--cluster" && i + 1 < argc) {
            clusterAddr = argv[++i];
        } else if (arg == "--worker-id" && i + 1 < argc) {
            workerId = argv[++i];
        } else if (arg == "--metrics-port" && i + 1 < argc) {
            metricsPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(0);
        } else if (arg == "--min-port" && i + 1 < argc) {
            cfg.webrtcMinPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(0);
        } else if (arg == "--max-port" && i + 1 < argc) {
            cfg.webrtcMaxPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(0);
        } else if (arg == "--stun-server" && i + 1 < argc) {
            cfg.stunServer = argv[++i];
        } else if (arg == "--stun-port" && i + 1 < argc) {
            cfg.stunPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(0);
        } else if (arg == "--turn-server" && i + 1 < argc) {
            cfg.turnServer = argv[++i];
        } else if (arg == "--turn-port" && i + 1 < argc) {
            cfg.turnPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(0);
        } else if (arg == "--turn-user" && i + 1 < argc) {
            cfg.turnUsername = argv[++i];
        } else if (arg == "--turn-pass" && i + 1 < argc) {
            cfg.turnPassword = argv[++i];
        } else if (arg == "--turn-transport" && i + 1 < argc) {
            cfg.turnTransport = argv[++i];
        } else if (arg == "--loopback") {
            cfg.includeLoopback = true;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    const std::string serverAddress = cfg.listenIp + ":" + std::to_string(cfg.grpcPort);
    framedag_webrtc::WebRtcAgentService service(cfg);

    grpc::ServerBuilder builder;
    builder.AddListeningPort(serverAddress, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);

    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    if (!server) {
        std::cerr << "Failed to start WebRTC Agent gRPC server on " << serverAddress << "\n";
        return 1;
    }

    std::unique_ptr<framedag_base::MetricsHttpServer> metricsServer;
    if (metricsPort > 0) {
        metricsServer = std::make_unique<framedag_base::MetricsHttpServer>(cfg.listenIp, metricsPort);
        metricsServer->start();
    }

    std::unique_ptr<framedag_cluster::ClusterWorkerClient> workerClient;
    if (!clusterAddr.empty()) {
        framedag_cluster::ClusterWorkerClient::Config wc;
        wc.clusterManagerAddress = clusterAddr;
        wc.workerId = workerId;
        wc.purpose = "webrtc";
        wc.ip = cfg.listenIp;
        wc.grpcPort = cfg.grpcPort;
        workerClient = std::make_unique<framedag_cluster::ClusterWorkerClient>(std::move(wc));
        workerClient->start();
    }

    std::cout << "framedag_webrtc_agent listening on " << serverAddress << '\n';
    while (!g_stopRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(100ms);
    }

    if (workerClient) workerClient->stop();
    if (metricsServer) metricsServer->stop();
    service.shutdown();
    server->Shutdown();
    return 0;
}

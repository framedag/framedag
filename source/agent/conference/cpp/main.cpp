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

#include "ConferenceAgentConfig.h"
#include "ConferenceAgentService.h"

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
              << "  --config <path>       Path to agent.toml configuration file\n"
              << "  --ip <ip>             gRPC listen IP (default: 127.0.0.1)\n"
              << "  --grpc-port <port>    gRPC listen port (default: 50054)\n"
              << "  --cluster <addr>      ClusterManager gRPC address (ip:port)\n"
              << "  --worker-id <id>      Worker ID for cluster registration\n"
              << "  --metrics-port <port> Optional Prometheus HTTP metrics port (default: 0)\n"
              << "  --webrtc <addr>       Direct WebRtcAgent gRPC address (ip:port)\n"
              << "  --audio <addr>        Direct AudioAgent gRPC address (ip:port)\n"
              << "  --video <addr>        Direct VideoAgent gRPC address (ip:port)\n"
              << "  --recording <addr>    Direct RecordingAgent gRPC address (ip:port)\n"
              << "  --streaming <addr>    Direct StreamingAgent gRPC address (ip:port)\n"
              << "  --analytics <addr>    Direct AnalyticsAgent gRPC address (ip:port)\n"
              << "  --sip <addr>          Direct SipGateway gRPC address (ip:port)\n"
              << "  --platform <addr>     Direct PlatformAgent gRPC address (ip:port)\n"
              << "  --internal-ip <ip>    Cascade InternalServer advertise IP\n"
              << "  --tls-cert <path>     Optional TLS cert for cascade InternalServer\n"
              << "  --tls-key <path>      Optional TLS key for cascade InternalServer\n"
              << "  --tls-ca <path>       Optional CA cert for cascade InternalClient\n"
              << "  --help                Show this help message\n";
}

} // namespace

int main(int argc, char** argv)
{
    framedag_conference::ConferenceAgentConfig cfg;
    uint16_t metricsPort = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            cfg = framedag_conference::ConferenceAgentConfig::loadFromToml(argv[++i]);
        } else if (arg == "--ip" && i + 1 < argc) {
            cfg.grpcIp = argv[++i];
        } else if (arg == "--grpc-port" && i + 1 < argc) {
            cfg.grpcPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(cfg.grpcPort);
        } else if (arg == "--cluster" && i + 1 < argc) {
            cfg.clusterManagerAddress = argv[++i];
        } else if (arg == "--worker-id" && i + 1 < argc) {
            cfg.workerId = argv[++i];
        } else if (arg == "--metrics-port" && i + 1 < argc) {
            metricsPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(0);
        } else if (arg == "--webrtc" && i + 1 < argc) {
            cfg.webrtcAgentAddress = argv[++i];
        } else if (arg == "--audio" && i + 1 < argc) {
            cfg.audioAgentAddress = argv[++i];
        } else if (arg == "--video" && i + 1 < argc) {
            cfg.videoAgentAddress = argv[++i];
        } else if (arg == "--recording" && i + 1 < argc) {
            cfg.recordingAgentAddress = argv[++i];
        } else if (arg == "--streaming" && i + 1 < argc) {
            cfg.streamingAgentAddress = argv[++i];
        } else if (arg == "--analytics" && i + 1 < argc) {
            cfg.analyticsAgentAddress = argv[++i];
        } else if (arg == "--sip" && i + 1 < argc) {
            cfg.sipGatewayAddress = argv[++i];
        } else if (arg == "--platform" && i + 1 < argc) {
            cfg.platformAgentAddress = argv[++i];
        } else if (arg == "--internal-ip" && i + 1 < argc) {
            cfg.internalIp = argv[++i];
        } else if (arg == "--tls-cert" && i + 1 < argc) {
            cfg.tlsCertFile = argv[++i];
        } else if (arg == "--tls-key" && i + 1 < argc) {
            cfg.tlsKeyFile = argv[++i];
        } else if (arg == "--tls-ca" && i + 1 < argc) {
            cfg.tlsCaFile = argv[++i];
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    const std::string serverAddress = cfg.grpcIp + ":" + std::to_string(cfg.grpcPort);
    framedag_conference::ConferenceAgentService service(cfg);

    grpc::ServerBuilder builder;
    builder.AddListeningPort(serverAddress, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);

    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    if (!server) {
        std::cerr << "Failed to start ConferenceAgent gRPC server on " << serverAddress << "\n";
        return 1;
    }

    std::unique_ptr<framedag_base::MetricsHttpServer> metricsServer;
    if (metricsPort > 0) {
        metricsServer = std::make_unique<framedag_base::MetricsHttpServer>(cfg.grpcIp, metricsPort);
        metricsServer->start();
    }

    std::unique_ptr<framedag_cluster::ClusterWorkerClient> workerClient;
    if (!cfg.clusterManagerAddress.empty()) {
        framedag_cluster::ClusterWorkerClient::Config wc;
        wc.clusterManagerAddress = cfg.clusterManagerAddress;
        wc.workerId = cfg.workerId;
        wc.purpose = "conference";
        wc.ip = cfg.grpcIp;
        wc.grpcPort = cfg.grpcPort;
        workerClient = std::make_unique<framedag_cluster::ClusterWorkerClient>(std::move(wc));
        workerClient->start();
    }

    std::cout << "framedag_conference_agent listening on " << serverAddress << '\n';
    while (!g_stopRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(100ms);
    }

    if (workerClient) workerClient->stop();
    if (metricsServer) metricsServer->stop();
    service.shutdown();
    server->Shutdown();
    return 0;
}

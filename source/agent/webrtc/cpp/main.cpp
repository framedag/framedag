// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#include <grpcpp/grpcpp.h>

#include "WebRtcAgentConfig.h"
#include "WebRtcAgentService.h"

namespace {

std::atomic<bool> g_stopRequested{false};

void handleSignal(int /*sig*/)
{
    g_stopRequested.store(true, std::memory_order_release);
}

void printUsage(const char* prog)
{
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --config <path>      Path to agent.toml configuration file\n"
              << "  --ip <ip>            gRPC listen IP (default: 127.0.0.1)\n"
              << "  --grpc-port <port>   gRPC listen port (default: 50051)\n"
              << "  --min-port <port>    WebRTC ICE min port (default: 0)\n"
              << "  --max-port <port>    WebRTC ICE max port (default: 0)\n"
              << "  --loopback           Include 127.0.0.1 loopback ICE candidate\n"
              << "  --help               Show this help message\n";
}

} // namespace

int main(int argc, char** argv)
{
    owt_webrtc::WebRtcAgentConfig cfg;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            cfg = owt_webrtc::WebRtcAgentConfig::loadFromToml(argv[++i]);
        } else if (arg == "--ip" && i + 1 < argc) {
            cfg.listenIp = argv[++i];
        } else if (arg == "--grpc-port" && i + 1 < argc) {
            cfg.grpcPort = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--min-port" && i + 1 < argc) {
            cfg.webrtcMinPort = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--max-port" && i + 1 < argc) {
            cfg.webrtcMaxPort = static_cast<uint16_t>(std::stoi(argv[++i]));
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
    owt_webrtc::WebRtcAgentService service(cfg);

    grpc::ServerBuilder builder;
    builder.AddListeningPort(serverAddress, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);

    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    if (!server) {
        std::cerr << "Failed to start WebRTC Agent gRPC server on " << serverAddress << "\n";
        return 1;
    }

    std::cout << "owt_webrtc_agent listening on " << serverAddress << std::endl;
    while (!g_stopRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    service.shutdown();
    server->Shutdown();
    return 0;
}

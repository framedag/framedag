// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#include <grpcpp/grpcpp.h>

#include "AudioAgentConfig.h"
#include "AudioAgentService.h"

namespace {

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
              << "  --grpc-port <port>    gRPC listen port (default: 50052)\n"
              << "  --internal-ip <ip>    Internal TCP advertise IP (default: 127.0.0.1)\n"
              << "  --min-port <port>     Internal TCP min port (default: 0)\n"
              << "  --max-port <port>     Internal TCP max port (default: 0)\n"
              << "  --help                Show this help message\n";
}

} // namespace

int main(int argc, char** argv)
{
    owt_audio::AudioAgentConfig cfg;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            cfg = owt_audio::AudioAgentConfig::loadFromToml(argv[++i]);
        } else if (arg == "--ip" && i + 1 < argc) {
            cfg.grpcIp = argv[++i];
        } else if (arg == "--grpc-port" && i + 1 < argc) {
            cfg.grpcPort = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--internal-ip" && i + 1 < argc) {
            cfg.internalIp = argv[++i];
        } else if (arg == "--min-port" && i + 1 < argc) {
            cfg.internalMinPort = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--max-port" && i + 1 < argc) {
            cfg.internalMaxPort = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    const std::string serverAddress = cfg.grpcIp + ":" + std::to_string(cfg.grpcPort);
    owt_audio::AudioAgentService service(cfg);

    grpc::ServerBuilder builder;
    builder.AddListeningPort(serverAddress, grpc::InsecureServerCredentials());
    builder.RegisterService(&service);

    std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
    if (!server) {
        std::cerr << "Failed to start Audio Agent gRPC server on " << serverAddress << "\n";
        return 1;
    }

    std::cout << "owt_audio_agent listening on " << serverAddress << std::endl;
    while (!g_stopRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    service.shutdown();
    server->Shutdown();
    return 0;
}

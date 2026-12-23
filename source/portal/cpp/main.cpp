// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

#include <CliParse.h>

#include "PortalConfig.h"
#include "PortalServer.h"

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
              << "  --config <path>           Path to portal.toml\n"
              << "  --ip <ip>                 WebSocket listen IP (default: 127.0.0.1)\n"
              << "  --port <port>             WebSocket listen port (default: 8080)\n"
              << "  --cluster <addr>          ClusterManager gRPC address (ip:port)\n"
              << "  --conference <addr>       Direct ConferenceAgent gRPC address (ip:port)\n"
              << "  --management-api <addr>   Management API HTTP(S) address (ip:port)\n"
              << "  --management-api-tls      Use HTTPS when calling Management API\n"
              << "  --jwks-uri <url>          JWKS URL for local Room JWT verification\n"
              << "  --internal-token <tok>    Bearer token for /internal/tokens/consume (or env FRAMEDAG_INTERNAL_TOKEN)\n"
              << "  --tls-cert <path>         PEM TLS certificate chain for WSS\n"
              << "  --tls-key <path>          PEM TLS private key for WSS\n"
              << "  --help                    Show this help message\n";
}

} // namespace

int main(int argc, char** argv)
{
    framedag_portal::PortalConfig cfg;

    if (const char* envInt = std::getenv("FRAMEDAG_INTERNAL_TOKEN"); envInt && *envInt) {
        cfg.internalToken = envInt;
    }

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            cfg = framedag_portal::PortalConfig::loadFromToml(argv[++i]);
        } else if (arg == "--ip" && i + 1 < argc) {
            cfg.wsIp = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            cfg.wsPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(cfg.wsPort);
        } else if (arg == "--cluster" && i + 1 < argc) {
            cfg.clusterManagerAddress = argv[++i];
        } else if (arg == "--conference" && i + 1 < argc) {
            cfg.conferenceAddress = argv[++i];
        } else if (arg == "--management-api" && i + 1 < argc) {
            cfg.managementApiAddress = argv[++i];
        } else if (arg == "--management-api-tls") {
            cfg.managementApiTls = true;
        } else if (arg == "--jwks-uri" && i + 1 < argc) {
            cfg.jwksUri = argv[++i];
        } else if (arg == "--internal-token" && i + 1 < argc) {
            cfg.internalToken = argv[++i];
        } else if (arg == "--tls-cert" && i + 1 < argc) {
            cfg.tlsCertFile = argv[++i];
        } else if (arg == "--tls-key" && i + 1 < argc) {
            cfg.tlsKeyFile = argv[++i];
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    framedag_portal::PortalServer server(cfg);
    if (!server.start()) {
        std::cerr << "Failed to start framedag_portal\n";
        return 1;
    }

    std::string err;
    server.registerWithCluster(err);

    std::cout << "framedag_portal listening on "
              << (server.isTlsEnabled() ? "wss://" : "ws://")
              << cfg.wsIp << ":" << server.listeningPort() << '\n';
    while (!g_stopRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(100ms);
    }

    server.stop();
    return 0;
}

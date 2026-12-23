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

#include "ManagementApiConfig.h"
#include "ManagementApiServer.h"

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
              << "  --config <path>          Path to management_api.toml\n"
              << "  --ip <ip>                HTTP listen IP (default: 127.0.0.1)\n"
              << "  --port <port>            HTTP listen port (default: 3000)\n"
              << "  --db <path>              SQLite database path (default: framedag_management.db)\n"
              << "  --cluster <addr>         ClusterManager gRPC address (ip:port)\n"
              << "  --conference <addr>      Direct ConferenceAgent gRPC address (ip:port)\n"
              << "  --portal <host>          Default Portal host:port (default: 127.0.0.1:8080)\n"
              << "  --signing-key <path>     Ed25519 private key PEM path (auto-generated if missing)\n"
              << "  --internal-token <tok>   Shared bearer token for /internal/* (or env FRAMEDAG_INTERNAL_TOKEN)\n"
              << "  --admin-user <user>      Bootstrap admin username (default: admin)\n"
              << "  --admin-password <pass>  Bootstrap admin password (or env FRAMEDAG_ADMIN_PASSWORD)\n"
              << "  --bootstrap-api-key <k>  Optional pre-seeded framedag_sk_... API key\n"
              << "  --oidc-issuer <url>      Enable OIDC login with issuer URL\n"
              << "  --oidc-client-id <id>    OIDC client_id\n"
              << "  --tls-cert <path>        PEM TLS certificate chain for HTTPS\n"
              << "  --tls-key <path>         PEM TLS private key for HTTPS\n"
              << "  --demo-dir <path>        Directory containing demo index.html to serve on /\n"
              << "  --help                   Show this help message\n";
}

} // namespace

int main(int argc, char** argv)
{
    framedag_mgmt::ManagementApiConfig cfg;

    if (const char* envPwd = std::getenv("FRAMEDAG_ADMIN_PASSWORD"); envPwd && *envPwd) {
        cfg.bootstrapAdminPassword = envPwd;
    }
    if (const char* envInt = std::getenv("FRAMEDAG_INTERNAL_TOKEN"); envInt && *envInt) {
        cfg.internalToken = envInt;
    }

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            cfg = framedag_mgmt::ManagementApiConfig::loadFromToml(argv[++i]);
        } else if (arg == "--ip" && i + 1 < argc) {
            cfg.httpIp = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            cfg.httpPort = framedag_common::parseNumber<uint16_t>(argv[++i]).value_or(cfg.httpPort);
        } else if (arg == "--db" && i + 1 < argc) {
            cfg.dbPath = argv[++i];
        } else if (arg == "--cluster" && i + 1 < argc) {
            cfg.clusterManagerAddress = argv[++i];
        } else if (arg == "--conference" && i + 1 < argc) {
            cfg.conferenceAddress = argv[++i];
        } else if (arg == "--portal" && i + 1 < argc) {
            cfg.portalHost = argv[++i];
        } else if (arg == "--signing-key" && i + 1 < argc) {
            cfg.signingKeyFile = argv[++i];
        } else if (arg == "--internal-token" && i + 1 < argc) {
            cfg.internalToken = argv[++i];
        } else if (arg == "--admin-user" && i + 1 < argc) {
            cfg.bootstrapAdminUser = argv[++i];
        } else if (arg == "--admin-password" && i + 1 < argc) {
            cfg.bootstrapAdminPassword = argv[++i];
        } else if (arg == "--bootstrap-api-key" && i + 1 < argc) {
            cfg.bootstrapApiKey = argv[++i];
        } else if (arg == "--oidc-issuer" && i + 1 < argc) {
            cfg.oidc.enabled = true;
            cfg.oidc.issuer = argv[++i];
        } else if (arg == "--oidc-client-id" && i + 1 < argc) {
            cfg.oidc.clientId = argv[++i];
        } else if (arg == "--tls-cert" && i + 1 < argc) {
            cfg.tlsCertFile = argv[++i];
        } else if (arg == "--tls-key" && i + 1 < argc) {
            cfg.tlsKeyFile = argv[++i];
        } else if (arg == "--demo-dir" && i + 1 < argc) {
            cfg.demoDir = argv[++i];
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    framedag_mgmt::ManagementApiServer server(cfg);
    if (!server.start()) {
        std::cerr << "Failed to start framedag_management_api\n";
        return 1;
    }

    std::cout << "framedag_management_api listening on "
              << (server.isTlsEnabled() ? "https://" : "http://")
              << cfg.httpIp << ":" << server.listeningPort() << '\n';
    while (!g_stopRequested.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(100ms);
    }

    server.stop();
    return 0;
}

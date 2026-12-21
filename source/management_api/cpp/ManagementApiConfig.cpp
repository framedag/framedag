// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "ManagementApiConfig.h"

#include <toml++/toml.hpp>

namespace owt_mgmt {

ManagementApiConfig ManagementApiConfig::loadFromToml(const std::string& path)
{
    ManagementApiConfig cfg;
    auto tbl = toml::parse_file(path);

    if (auto api = tbl["management_api"].as_table()) {
        if (auto ip = (*api)["ip_address"].value<std::string>(); ip && !ip->empty()) {
            cfg.httpIp = *ip;
        }
        if (auto port = (*api)["port"].value<int64_t>()) {
            cfg.httpPort = static_cast<uint16_t>(*port);
        }
        if (auto db = (*api)["db_path"].value<std::string>(); db && !db->empty()) {
            cfg.dbPath = *db;
        }
        if (auto key = (*api)["token_signing_key"].value<std::string>(); key && !key->empty()) {
            cfg.tokenSigningKey = *key;
        }
        if (auto sid = (*api)["default_service_id"].value<std::string>(); sid && !sid->empty()) {
            cfg.defaultServiceId = *sid;
        }
        if (auto skey = (*api)["default_service_key"].value<std::string>(); skey && !skey->empty()) {
            cfg.defaultServiceKey = *skey;
        }
        if (auto cert = (*api)["tls_cert"].value<std::string>()) {
            cfg.tlsCertFile = *cert;
        }
        if (auto key = (*api)["tls_key"].value<std::string>()) {
            cfg.tlsKeyFile = *key;
        }
        if (auto demo = (*api)["demo_dir"].value<std::string>()) {
            cfg.demoDir = *demo;
        }
    }
    if (auto cluster = tbl["cluster"].as_table()) {
        if (auto addr = (*cluster)["manager_address"].value<std::string>()) {
            cfg.clusterManagerAddress = *addr;
        }
    }
    if (auto conf = tbl["conference"].as_table()) {
        if (auto addr = (*conf)["address"].value<std::string>()) {
            cfg.conferenceAddress = *addr;
        }
    }
    if (auto portal = tbl["portal"].as_table()) {
        if (auto host = (*portal)["host"].value<std::string>(); host && !host->empty()) {
            cfg.portalHost = *host;
        }
        if (auto sec = (*portal)["secure"].value<bool>()) {
            cfg.portalSecure = *sec;
        }
    }

    return cfg;
}

} // namespace owt_mgmt

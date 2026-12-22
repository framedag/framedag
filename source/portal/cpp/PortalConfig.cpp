// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "PortalConfig.h"

#include <toml++/toml.hpp>

namespace owt_portal {

PortalConfig PortalConfig::loadFromToml(const std::string& path)
{
    PortalConfig cfg;
    auto tbl = toml::parse_file(path);

    if (auto portal = tbl["portal"].as_table()) {
        if (auto ip = (*portal)["ip_address"].value<std::string>(); ip && !ip->empty()) {
            cfg.wsIp = *ip;
        }
        if (auto adv = (*portal)["advertise_ip"].value<std::string>()) {
            cfg.advertiseIp = *adv;
        }
        if (auto port = (*portal)["port"].value<int64_t>()) {
            cfg.wsPort = static_cast<uint16_t>(*port);
        }
        if (auto id = (*portal)["worker_id"].value<std::string>(); id && !id->empty()) {
            cfg.workerId = *id;
        }
        if (auto jwks = (*portal)["jwks_uri"].value<std::string>()) {
            cfg.jwksUri = *jwks;
        }
        if (auto iss = (*portal)["jwt_issuer"].value<std::string>(); iss && !iss->empty()) {
            cfg.jwtIssuer = *iss;
        }
        if (auto ot = (*portal)["enforce_one_time_token"].value<bool>()) {
            cfg.enforceOneTimeToken = *ot;
        }
        if (auto rkey = (*portal)["reconnection_key"].value<std::string>(); rkey && !rkey->empty()) {
            cfg.reconnectionTicketKey = *rkey;
        }
        if (auto ttl = (*portal)["reconnection_ticket_lifetime"].value<int64_t>(); ttl && *ttl > 0) {
            cfg.reconnectionTicketLifetimeSec = static_cast<int>(*ttl);
        }
        if (auto cert = (*portal)["tls_cert"].value<std::string>()) {
            cfg.tlsCertFile = *cert;
        }
        if (auto key = (*portal)["tls_key"].value<std::string>()) {
            cfg.tlsKeyFile = *key;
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
    if (auto mgmt = tbl["management_api"].as_table()) {
        if (auto addr = (*mgmt)["address"].value<std::string>()) {
            cfg.managementApiAddress = *addr;
        }
        if (auto tls = (*mgmt)["tls"].value<bool>()) {
            cfg.managementApiTls = *tls;
        }
        if (auto verify = (*mgmt)["tls_verify"].value<bool>()) {
            cfg.managementApiTlsVerify = *verify;
        }
        if (auto itok = (*mgmt)["internal_token"].value<std::string>()) {
            cfg.internalToken = *itok;
        }
    }

    return cfg;
}

} // namespace owt_portal

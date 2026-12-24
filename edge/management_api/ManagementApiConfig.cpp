// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "ManagementApiConfig.h"

#include <toml++/toml.hpp>

namespace framedag_mgmt {

namespace {

std::vector<std::string> readStringArray(const toml::node_view<toml::node>& node)
{
    std::vector<std::string> out;
    if (auto arr = node.as_array()) {
        for (const auto& item : *arr) {
            if (auto s = item.value<std::string>(); s && !s->empty()) {
                out.push_back(*s);
            }
        }
    }
    return out;
}

} // namespace

ManagementApiConfig ManagementApiConfig::loadFromToml(std::string_view path)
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
        if (auto origin = (*api)["cors_allowed_origin"].value<std::string>(); origin && !origin->empty()) {
            cfg.corsAllowedOrigin = *origin;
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

    if (auto auth = tbl["auth"].as_table()) {
        if (auto iss = (*auth)["issuer"].value<std::string>(); iss && !iss->empty()) {
            cfg.issuer = *iss;
        }
        if (auto kf = (*auth)["signing_key_file"].value<std::string>()) {
            cfg.signingKeyFile = *kf;
        }
        if (auto itok = (*auth)["internal_token"].value<std::string>()) {
            cfg.internalToken = *itok;
        }
        if (auto u = (*auth)["bootstrap_admin_user"].value<std::string>(); u && !u->empty()) {
            cfg.bootstrapAdminUser = *u;
        }
        if (auto p = (*auth)["bootstrap_admin_password"].value<std::string>()) {
            cfg.bootstrapAdminPassword = *p;
        }
        if (auto k = (*auth)["bootstrap_api_key"].value<std::string>()) {
            cfg.bootstrapApiKey = *k;
        }
        if (auto ttl = (*auth)["access_token_ttl_sec"].value<int64_t>(); ttl && *ttl > 0) {
            cfg.accessTokenTtlSec = static_cast<int>(*ttl);
        }
        if (auto ttl = (*auth)["refresh_token_ttl_sec"].value<int64_t>(); ttl && *ttl > 0) {
            cfg.refreshTokenTtlSec = static_cast<int>(*ttl);
        }
        if (auto ttl = (*auth)["session_token_ttl_sec"].value<int64_t>(); ttl && *ttl > 0) {
            cfg.sessionTokenTtlSec = static_cast<int>(*ttl);
        }
    }

    if (auto oidc = tbl["oidc"].as_table()) {
        if (auto en = (*oidc)["enabled"].value<bool>()) {
            cfg.oidc.enabled = *en;
        }
        if (auto v = (*oidc)["issuer"].value<std::string>()) {
            cfg.oidc.issuer = *v;
        }
        if (auto v = (*oidc)["jwks_uri"].value<std::string>()) {
            cfg.oidc.jwksUri = *v;
        }
        if (auto v = (*oidc)["authorization_endpoint"].value<std::string>()) {
            cfg.oidc.authorizationEndpoint = *v;
        }
        if (auto v = (*oidc)["token_endpoint"].value<std::string>()) {
            cfg.oidc.tokenEndpoint = *v;
        }
        if (auto v = (*oidc)["client_id"].value<std::string>()) {
            cfg.oidc.clientId = *v;
        }
        if (auto v = (*oidc)["client_secret"].value<std::string>()) {
            cfg.oidc.clientSecret = *v;
        }
        if (auto v = (*oidc)["redirect_uri"].value<std::string>()) {
            cfg.oidc.redirectUri = *v;
        }
        if (auto v = (*oidc)["scopes"].value<std::string>(); v && !v->empty()) {
            cfg.oidc.scopes = *v;
        }
        if (auto v = (*oidc)["role_claim"].value<std::string>(); v && !v->empty()) {
            cfg.oidc.roleClaim = *v;
        }
        if (auto v = (*oidc)["admin_role_value"].value<std::string>()) {
            cfg.oidc.adminRoleValue = *v;
        }
        if (auto v = (*oidc)["tls_verify"].value<bool>()) {
            cfg.oidc.tlsVerify = *v;
        }
        auto emails = readStringArray((*oidc)["allowed_emails"]);
        if (!emails.empty()) {
            cfg.oidc.allowedEmails = std::move(emails);
        }
        auto dscopes = readStringArray((*oidc)["default_scopes"]);
        if (!dscopes.empty()) {
            cfg.oidc.defaultScopes = std::move(dscopes);
        }
    }

    if (auto cluster = tbl["cluster"].as_table()) {
        if (auto addr = (*cluster)["manager_address"].value<std::string>()) {
            cfg.clusterManagerAddress = *addr;
        }
    }
    if (auto conf = tbl["media_hub"].as_table()) {
        if (auto addr = (*conf)["address"].value<std::string>()) {
            cfg.mediaHubAddress = *addr;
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

} // namespace framedag_mgmt

// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_MANAGEMENT_STORE_H_
#define FRAMEDAG_MANAGEMENT_STORE_H_

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

struct sqlite3;

namespace framedag_mgmt {

struct AdminUserRecord {
    std::string id;
    std::string username;
    std::string passwordHash;
    std::string role = "admin";
    bool disabled = false;
    int64_t createdAtMs = 0;
    int64_t updatedAtMs = 0;
};

struct RefreshSessionRecord {
    std::string id;
    std::string userId;
    std::string subject;
    std::vector<std::string> scopes;
    std::string tokenHash;
    int64_t expiresAtSec = 0;
    int64_t revokedAtSec = 0;
    int64_t createdAtMs = 0;
};

struct ApiKeyRecord {
    std::string id;
    std::string name;
    std::string keyPrefix;
    std::string secretHash;
    std::vector<std::string> scopes;
    int64_t expiresAtSec = 0; // 0 = never
    int64_t revokedAtSec = 0; // 0 = active
    int64_t lastUsedAtMs = 0;
    std::string createdBy;
    int64_t createdAtMs = 0;
};

struct AuditLogRecord {
    std::string id;
    std::string actorId;
    std::string actorKind;
    std::string action;
    std::string resource;
    int statusCode = 0;
    int64_t createdAtMs = 0;
};

struct ConsumedTokenRecord {
    std::string jti;
    std::string sessionId;
    std::string user;
    std::string role;
    std::string host;
    bool secure = false;
    int64_t expiresAtSec = 0;
    int64_t consumedAtSec = 0;
};

class ManagementStore {
public:
    ManagementStore() = default;
    ~ManagementStore();

    ManagementStore(const ManagementStore&) = delete;
    ManagementStore& operator=(const ManagementStore&) = delete;
    ManagementStore(ManagementStore&&) = delete;
    ManagementStore& operator=(ManagementStore&&) = delete;

    bool open(const std::string& dbPath);
    void close();

    // Admin Users
    [[nodiscard]] bool hasAnyAdminUser() const;
    [[nodiscard]] std::optional<AdminUserRecord> ensureAdminUser(const std::string& username,
                                                   const std::string& rawPassword,
                                                   const std::string& role = "admin");
    [[nodiscard]] std::optional<AdminUserRecord> getAdminByUsername(const std::string& username) const;
    [[nodiscard]] std::optional<AdminUserRecord> getAdminById(const std::string& id) const;

    // Refresh Sessions (HttpOnly cookie rotation)
    std::optional<RefreshSessionRecord> createRefreshSession(const std::string& userId,
                                                             const std::string& subject,
                                                             const std::vector<std::string>& scopes,
                                                             const std::string& rawTokenHash,
                                                             int64_t expiresAtSec);
    std::optional<RefreshSessionRecord> rotateRefreshSession(const std::string& oldTokenHash,
                                                             const std::string& newTokenHash,
                                                             int64_t newExpiresAtSec,
                                                             int64_t nowSec);
    bool revokeRefreshSessionByHash(const std::string& tokenHash, int64_t nowSec);

    // Prefixed Scoped API Keys (framedag_sk_<id>.<secret>)
    std::optional<ApiKeyRecord> insertApiKey(const ApiKeyRecord& rec);
    [[nodiscard]] std::optional<ApiKeyRecord> getApiKeyById(const std::string& id) const;
    [[nodiscard]] std::vector<ApiKeyRecord> listApiKeys() const;
    void touchApiKeyLastUsed(const std::string& id);
    bool revokeApiKey(const std::string& id, int64_t nowSec);
    bool deleteApiKey(const std::string& id);

    // Audit Logs
    void appendAuditLog(const std::string& actorId,
                        const std::string& actorKind,
                        const std::string& action,
                        const std::string& resource,
                        int statusCode);
    [[nodiscard]] std::vector<AuditLogRecord> listAuditLogs(int limit = 100) const;

    // MediaSessions CRUD (cluster-wide for authorized principals)
    std::optional<nlohmann::json> createMediaSession(const std::string& ownerId,
                                             const std::string& name,
                                             const nlohmann::json& options = nlohmann::json::object());
    [[nodiscard]] std::optional<nlohmann::json> getMediaSessionById(const std::string& sessionId) const;
    [[nodiscard]] std::vector<nlohmann::json> listMediaSessions(int page = 1, int perPage = 50) const;
    std::optional<nlohmann::json> updateMediaSession(const std::string& sessionId,
                                             const nlohmann::json& updates);
    bool deleteMediaSession(const std::string& sessionId);

    // One-time MediaSession JWT tracking
    bool registerTokenJti(const ConsumedTokenRecord& rec);
    std::optional<ConsumedTokenRecord> consumeTokenJti(const std::string& jti, int64_t nowSec);

    static nlohmann::json defaultMediaSessionConfig(const std::string& id,
                                            const std::string& name,
                                            const nlohmann::json& options);

private:
    [[nodiscard]] static std::string generateId(std::string_view prefix);
    [[nodiscard]] static std::vector<std::string> parseScopes(std::string_view scopesJson);
    bool execSql(const char* sql) const;

    mutable std::mutex m_mutex;
    sqlite3* m_db = nullptr;
};

} // namespace framedag_mgmt

#endif // FRAMEDAG_MANAGEMENT_STORE_H_

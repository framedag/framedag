// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "ManagementStore.h"

#include <chrono>

#include <sqlite3.h>

#include <Crypto.h>

namespace framedag_mgmt {

namespace {

using json = nlohmann::json;

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int64_t nowSec()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    explicit StmtGuard(sqlite3_stmt* s) noexcept : stmt(s) {}
    StmtGuard(const StmtGuard&) = delete;
    StmtGuard& operator=(const StmtGuard&) = delete;
    StmtGuard(StmtGuard&&) = delete;
    StmtGuard& operator=(StmtGuard&&) = delete;
    ~StmtGuard()
    {
        if (stmt) {
            sqlite3_finalize(stmt);
        }
    }
};

std::string colText(sqlite3_stmt* stmt, int col)
{
    const unsigned char* txt = sqlite3_column_text(stmt, col);
    return txt ? reinterpret_cast<const char*>(txt) : "";
}

} // namespace

ManagementStore::~ManagementStore()
{
    close();
}

std::string ManagementStore::generateId(std::string_view prefix)
{
    std::string out(prefix);
    out += framedag_auth::randomHex(6);
    return out;
}

std::vector<std::string> ManagementStore::parseScopes(std::string_view scopesJson)
{
    std::vector<std::string> out;
    auto parsed = json::parse(scopesJson.begin(), scopesJson.end(), nullptr, false);
    if (!parsed.is_discarded() && parsed.is_array()) {
        for (const auto& item : parsed) {
            if (item.is_string()) {
                out.push_back(item.get<std::string>());
            }
        }
    }
    return out;
}

bool ManagementStore::execSql(const char* sql) const
{
    if (!m_db) {
        return false;
    }
    char* errMsg = nullptr;
    const int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, &errMsg);
    if (errMsg) {
        sqlite3_free(errMsg);
    }
    return rc == SQLITE_OK;
}

bool ManagementStore::open(const std::string& dbPath)
{
    std::scoped_lock lock(m_mutex);
    if (m_db) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
    if (sqlite3_open(dbPath.c_str(), &m_db) != SQLITE_OK || !m_db) {
        if (m_db) {
            sqlite3_close(m_db);
            m_db = nullptr;
        }
        return false;
    }

    if (dbPath != ":memory:") {
        execSql("PRAGMA journal_mode=WAL;");
    }
    execSql("PRAGMA foreign_keys=ON;");

    const char* schema = R"(
        CREATE TABLE IF NOT EXISTS admin_users (
            id TEXT PRIMARY KEY,
            username TEXT UNIQUE NOT NULL,
            password_hash TEXT NOT NULL,
            role TEXT NOT NULL DEFAULT 'admin',
            disabled INTEGER NOT NULL DEFAULT 0,
            created_at INTEGER NOT NULL,
            updated_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS refresh_sessions (
            id TEXT PRIMARY KEY,
            user_id TEXT NOT NULL,
            subject TEXT NOT NULL,
            scopes_json TEXT NOT NULL,
            token_hash TEXT UNIQUE NOT NULL,
            expires_at INTEGER NOT NULL,
            revoked_at INTEGER NOT NULL DEFAULT 0,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS api_keys (
            id TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            key_prefix TEXT NOT NULL,
            secret_hash TEXT NOT NULL,
            scopes_json TEXT NOT NULL,
            expires_at INTEGER NOT NULL DEFAULT 0,
            revoked_at INTEGER NOT NULL DEFAULT 0,
            last_used_at INTEGER NOT NULL DEFAULT 0,
            created_by TEXT NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS audit_logs (
            id TEXT PRIMARY KEY,
            actor_id TEXT NOT NULL,
            actor_kind TEXT NOT NULL,
            action TEXT NOT NULL,
            resource TEXT NOT NULL,
            status_code INTEGER NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS media_sessions (
            id TEXT PRIMARY KEY,
            owner_id TEXT NOT NULL,
            name TEXT NOT NULL,
            config_json TEXT NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS consumed_tokens (
            jti TEXT PRIMARY KEY,
            session_id TEXT NOT NULL,
            user TEXT NOT NULL,
            role TEXT NOT NULL,
            host TEXT NOT NULL,
            secure INTEGER NOT NULL DEFAULT 0,
            expires_at INTEGER NOT NULL,
            consumed_at INTEGER NOT NULL DEFAULT 0
        );
    )";
    return execSql(schema);
}

void ManagementStore::close()
{
    std::scoped_lock lock(m_mutex);
    if (m_db) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

// ---------- Admin Users ----------

bool ManagementStore::hasAnyAdminUser() const
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return false;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(1) FROM admin_users;", -1, &raw, nullptr) != SQLITE_OK) {
        return false;
    }
    StmtGuard guard(raw);
    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        return false;
    }
    return sqlite3_column_int64(guard.stmt, 0) > 0;
}

std::optional<AdminUserRecord> ManagementStore::ensureAdminUser(const std::string& username,
                                                                const std::string& rawPassword,
                                                                const std::string& role)
{
    if (auto existing = getAdminByUsername(username)) {
        return existing;
    }
    std::scoped_lock lock(m_mutex);
    if (!m_db || username.empty() || rawPassword.empty()) {
        return std::nullopt;
    }
    const std::string id = generateId("usr_");
    const std::string hash = framedag_auth::hashPasswordScrypt(rawPassword);
    const int64_t ts = nowMs();

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT INTO admin_users (id, username, password_hash, role, disabled, created_at, updated_at) "
            "VALUES (?, ?, ?, ?, 0, ?, ?);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, username.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, hash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, role.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 5, ts);
    sqlite3_bind_int64(guard.stmt, 6, ts);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return std::nullopt;
    }
    return AdminUserRecord{id, username, hash, role, false, ts, ts};
}

std::optional<AdminUserRecord> ManagementStore::getAdminByUsername(const std::string& username) const
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return std::nullopt;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "SELECT id, username, password_hash, role, disabled, created_at, updated_at "
            "FROM admin_users WHERE username = ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, username.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        return std::nullopt;
    }
    return AdminUserRecord{
        colText(guard.stmt, 0),
        colText(guard.stmt, 1),
        colText(guard.stmt, 2),
        colText(guard.stmt, 3),
        sqlite3_column_int(guard.stmt, 4) != 0,
        sqlite3_column_int64(guard.stmt, 5),
        sqlite3_column_int64(guard.stmt, 6),
    };
}

std::optional<AdminUserRecord> ManagementStore::getAdminById(const std::string& id) const
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return std::nullopt;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "SELECT id, username, password_hash, role, disabled, created_at, updated_at "
            "FROM admin_users WHERE id = ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        return std::nullopt;
    }
    return AdminUserRecord{
        colText(guard.stmt, 0),
        colText(guard.stmt, 1),
        colText(guard.stmt, 2),
        colText(guard.stmt, 3),
        sqlite3_column_int(guard.stmt, 4) != 0,
        sqlite3_column_int64(guard.stmt, 5),
        sqlite3_column_int64(guard.stmt, 6),
    };
}

// ---------- Refresh Sessions ----------

std::optional<RefreshSessionRecord> ManagementStore::createRefreshSession(
    const std::string& userId,
    const std::string& subject,
    const std::vector<std::string>& scopes,
    const std::string& tokenHash,
    int64_t expiresAtSec)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db || userId.empty() || tokenHash.empty()) {
        return std::nullopt;
    }
    const std::string id = generateId("ses_");
    const std::string scopesJson = json(scopes).dump();
    const int64_t ts = nowMs();

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT INTO refresh_sessions (id, user_id, subject, scopes_json, token_hash, expires_at, revoked_at, created_at) "
            "VALUES (?, ?, ?, ?, ?, ?, 0, ?);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, userId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, subject.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, scopesJson.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 5, tokenHash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 6, expiresAtSec);
    sqlite3_bind_int64(guard.stmt, 7, ts);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return std::nullopt;
    }
    return RefreshSessionRecord{id, userId, subject, scopes, tokenHash, expiresAtSec, 0, ts};
}

std::optional<RefreshSessionRecord> ManagementStore::rotateRefreshSession(
    const std::string& oldTokenHash,
    const std::string& newTokenHash,
    int64_t newExpiresAtSec,
    int64_t nowS)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db || oldTokenHash.empty() || newTokenHash.empty()) {
        return std::nullopt;
    }

    RefreshSessionRecord old;
    {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(
                m_db,
                "SELECT id, user_id, subject, scopes_json, token_hash, expires_at, revoked_at, created_at "
                "FROM refresh_sessions WHERE token_hash = ?;",
                -1, &raw, nullptr) != SQLITE_OK) {
            return std::nullopt;
        }
        StmtGuard guard(raw);
        sqlite3_bind_text(guard.stmt, 1, oldTokenHash.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
            return std::nullopt;
        }
        old.id = colText(guard.stmt, 0);
        old.userId = colText(guard.stmt, 1);
        old.subject = colText(guard.stmt, 2);
        old.scopes = parseScopes(colText(guard.stmt, 3));
        old.tokenHash = colText(guard.stmt, 4);
        old.expiresAtSec = sqlite3_column_int64(guard.stmt, 5);
        old.revokedAtSec = sqlite3_column_int64(guard.stmt, 6);
        old.createdAtMs = sqlite3_column_int64(guard.stmt, 7);
    }

    if (old.revokedAtSec != 0 || old.expiresAtSec <= nowS) {
        return std::nullopt;
    }

    // Revoke old session atomically
    {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(
                m_db,
                "UPDATE refresh_sessions SET revoked_at = ? WHERE id = ? AND revoked_at = 0;",
                -1, &raw, nullptr) != SQLITE_OK) {
            return std::nullopt;
        }
        StmtGuard guard(raw);
        sqlite3_bind_int64(guard.stmt, 1, nowS);
        sqlite3_bind_text(guard.stmt, 2, old.id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(guard.stmt) != SQLITE_DONE || sqlite3_changes(m_db) != 1) {
            return std::nullopt;
        }
    }

    const std::string newId = generateId("ses_");
    const std::string scopesJson = json(old.scopes).dump();
    const int64_t ts = nowMs();
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT INTO refresh_sessions (id, user_id, subject, scopes_json, token_hash, expires_at, revoked_at, created_at) "
            "VALUES (?, ?, ?, ?, ?, ?, 0, ?);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, newId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, old.userId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, old.subject.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, scopesJson.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 5, newTokenHash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 6, newExpiresAtSec);
    sqlite3_bind_int64(guard.stmt, 7, ts);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return std::nullopt;
    }
    return RefreshSessionRecord{newId, old.userId, old.subject, old.scopes, newTokenHash, newExpiresAtSec, 0, ts};
}

bool ManagementStore::revokeRefreshSessionByHash(const std::string& tokenHash, int64_t nowS)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db || tokenHash.empty()) {
        return false;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "UPDATE refresh_sessions SET revoked_at = ? WHERE token_hash = ? AND revoked_at = 0;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return false;
    }
    StmtGuard guard(raw);
    sqlite3_bind_int64(guard.stmt, 1, nowS);
    sqlite3_bind_text(guard.stmt, 2, tokenHash.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(guard.stmt) == SQLITE_DONE && sqlite3_changes(m_db) > 0;
}

// ---------- API Keys ----------

std::optional<ApiKeyRecord> ManagementStore::insertApiKey(const ApiKeyRecord& rec)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db || rec.id.empty() || rec.name.empty() || rec.secretHash.empty()) {
        return std::nullopt;
    }
    const std::string scopesJson = json(rec.scopes).dump();
    const int64_t ts = rec.createdAtMs > 0 ? rec.createdAtMs : nowMs();

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT OR IGNORE INTO api_keys "
            "(id, name, key_prefix, secret_hash, scopes_json, expires_at, revoked_at, last_used_at, created_by, created_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, rec.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, rec.name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, rec.keyPrefix.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, rec.secretHash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 5, scopesJson.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 6, rec.expiresAtSec);
    sqlite3_bind_int64(guard.stmt, 7, rec.revokedAtSec);
    sqlite3_bind_int64(guard.stmt, 8, rec.lastUsedAtMs);
    sqlite3_bind_text(guard.stmt, 9, rec.createdBy.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 10, ts);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return std::nullopt;
    }
    ApiKeyRecord out = rec;
    out.createdAtMs = ts;
    return out;
}

std::optional<ApiKeyRecord> ManagementStore::getApiKeyById(const std::string& id) const
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return std::nullopt;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "SELECT id, name, key_prefix, secret_hash, scopes_json, expires_at, revoked_at, last_used_at, created_by, created_at "
            "FROM api_keys WHERE id = ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        return std::nullopt;
    }
    return ApiKeyRecord{
        colText(guard.stmt, 0),
        colText(guard.stmt, 1),
        colText(guard.stmt, 2),
        colText(guard.stmt, 3),
        parseScopes(colText(guard.stmt, 4)),
        sqlite3_column_int64(guard.stmt, 5),
        sqlite3_column_int64(guard.stmt, 6),
        sqlite3_column_int64(guard.stmt, 7),
        colText(guard.stmt, 8),
        sqlite3_column_int64(guard.stmt, 9),
    };
}

std::vector<ApiKeyRecord> ManagementStore::listApiKeys() const
{
    std::scoped_lock lock(m_mutex);
    std::vector<ApiKeyRecord> out;
    if (!m_db) {
        return out;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "SELECT id, name, key_prefix, secret_hash, scopes_json, expires_at, revoked_at, last_used_at, created_by, created_at "
            "FROM api_keys ORDER BY created_at DESC;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return out;
    }
    StmtGuard guard(raw);
    while (sqlite3_step(guard.stmt) == SQLITE_ROW) {
        out.push_back(ApiKeyRecord{
            colText(guard.stmt, 0),
            colText(guard.stmt, 1),
            colText(guard.stmt, 2),
            colText(guard.stmt, 3),
            parseScopes(colText(guard.stmt, 4)),
            sqlite3_column_int64(guard.stmt, 5),
            sqlite3_column_int64(guard.stmt, 6),
            sqlite3_column_int64(guard.stmt, 7),
            colText(guard.stmt, 8),
            sqlite3_column_int64(guard.stmt, 9),
        });
    }
    return out;
}

void ManagementStore::touchApiKeyLastUsed(const std::string& id)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "UPDATE api_keys SET last_used_at = ? WHERE id = ?;",
                           -1, &raw, nullptr) != SQLITE_OK) {
        return;
    }
    StmtGuard guard(raw);
    sqlite3_bind_int64(guard.stmt, 1, nowMs());
    sqlite3_bind_text(guard.stmt, 2, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(guard.stmt);
}

bool ManagementStore::revokeApiKey(const std::string& id, int64_t nowS)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return false;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "UPDATE api_keys SET revoked_at = ? WHERE id = ? AND revoked_at = 0;",
                           -1, &raw, nullptr) != SQLITE_OK) {
        return false;
    }
    StmtGuard guard(raw);
    sqlite3_bind_int64(guard.stmt, 1, nowS);
    sqlite3_bind_text(guard.stmt, 2, id.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(guard.stmt) == SQLITE_DONE && sqlite3_changes(m_db) > 0;
}

bool ManagementStore::deleteApiKey(const std::string& id)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return false;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "DELETE FROM api_keys WHERE id = ?;", -1, &raw, nullptr) != SQLITE_OK) {
        return false;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(guard.stmt) == SQLITE_DONE && sqlite3_changes(m_db) > 0;
}

// ---------- Audit Logs ----------

void ManagementStore::appendAuditLog(const std::string& actorId,
                                     const std::string& actorKind,
                                     const std::string& action,
                                     const std::string& resource,
                                     int statusCode)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return;
    }
    const std::string id = generateId("aud_");
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT INTO audit_logs (id, actor_id, actor_kind, action, resource, status_code, created_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, actorId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, actorKind.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, action.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 5, resource.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(guard.stmt, 6, statusCode);
    sqlite3_bind_int64(guard.stmt, 7, nowMs());
    sqlite3_step(guard.stmt);
}

std::vector<AuditLogRecord> ManagementStore::listAuditLogs(int limit) const
{
    std::scoped_lock lock(m_mutex);
    std::vector<AuditLogRecord> out;
    if (!m_db) {
        return out;
    }
    const int safeLimit = (limit > 0 && limit <= 500) ? limit : 100;
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "SELECT id, actor_id, actor_kind, action, resource, status_code, created_at "
            "FROM audit_logs ORDER BY created_at DESC LIMIT ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return out;
    }
    StmtGuard guard(raw);
    sqlite3_bind_int(guard.stmt, 1, safeLimit);
    while (sqlite3_step(guard.stmt) == SQLITE_ROW) {
        out.push_back(AuditLogRecord{
            colText(guard.stmt, 0),
            colText(guard.stmt, 1),
            colText(guard.stmt, 2),
            colText(guard.stmt, 3),
            colText(guard.stmt, 4),
            sqlite3_column_int(guard.stmt, 5),
            sqlite3_column_int64(guard.stmt, 6),
        });
    }
    return out;
}

// ---------- MediaSessions ----------

json ManagementStore::defaultMediaSessionConfig(const std::string& id,
                                        const std::string& name,
                                        const json& options)
{
    json session = {
        {"_id", id},
        {"name", name},
        {"inputLimit", -1},
        {"endpointLimit", -1},
        {"roles", json::array({
            {{"role", "presenter"},
             {"publish", {{"audio", true}, {"video", true}}},
             {"subscribe", {{"audio", true}, {"video", true}}}},
            {{"role", "viewer"},
             {"publish", {{"audio", false}, {"video", false}}},
             {"subscribe", {{"audio", true}, {"video", true}}}},
            {{"role", "audio_only_presenter"},
             {"publish", {{"audio", true}, {"video", false}}},
             {"subscribe", {{"audio", true}, {"video", false}}}},
            {{"role", "video_only_presenter"},
             {"publish", {{"audio", false}, {"video", true}}},
             {"subscribe", {{"audio", false}, {"video", true}}}},
            {{"role", "sip"},
             {"publish", {{"audio", true}, {"video", true}}},
             {"subscribe", {{"audio", true}, {"video", true}}}},
        })},
        {"views", json::array({
            {{"label", "common"},
             {"audio", {{"format", {{"codec", "opus"}, {"sampleRate", 48000}, {"channelNum", 2}}}, {"vad", true}}},
             {"video", {{"format", {{"codec", "vp8"}}},
                        {"parameters", {{"resolution", {{"width", 640}, {"height", 480}}},
                                        {"framerate", 30},
                                        {"keyFrameInterval", 2}}}}}},
        })},
        {"mediaIn", {
            {"audio", json::array({{{"codec", "opus"}, {"sampleRate", 48000}, {"channelNum", 2}},
                                   {{"codec", "pcmu"}}, {{"codec", "pcma"}}})},
            {"video", json::array({{{"codec", "vp8"}}, {{"codec", "vp9"}},
                                   {{"codec", "h264"}}, {{"codec", "h265"}}})},
        }},
        {"mediaOut", {
            {"audio", json::array({{{"codec", "opus"}, {"sampleRate", 48000}, {"channelNum", 2}},
                                   {{"codec", "pcmu"}}, {{"codec", "pcma"}}})},
            {"video", {
                {"format", json::array({{{"codec", "vp8"}}, {{"codec", "vp9"}},
                                        {{"codec", "h264"}}, {{"codec", "h265"}}})},
            }},
        }},
    };

    if (options.is_object()) {
        for (const auto& [k, v] : options.items()) {
            if (k != "_id") {
                session[k] = v;
            }
        }
    }
    session["_id"] = id;
    session["name"] = session.value("name", name);
    return session;
}

std::optional<json> ManagementStore::createMediaSession(const std::string& ownerId,
                                                const std::string& name,
                                                const json& options)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db || name.empty()) {
        return std::nullopt;
    }
    const std::string id = generateId("session_");
    const json session = defaultMediaSessionConfig(id, name, options);
    const std::string serialized = session.dump();

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT INTO media_sessions (id, owner_id, name, config_json, created_at) VALUES (?, ?, ?, ?, ?);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, ownerId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, serialized.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 5, nowMs());
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return std::nullopt;
    }
    return std::optional<json>(std::in_place, session);
}

std::optional<json> ManagementStore::getMediaSessionById(const std::string& sessionId) const
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return std::nullopt;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "SELECT config_json FROM media_sessions WHERE id = ?;",
                           -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        return std::nullopt;
    }
    auto parsed = json::parse(colText(guard.stmt, 0), nullptr, false);
    if (parsed.is_discarded()) {
        return std::nullopt;
    }
    return parsed;
}

std::vector<json> ManagementStore::listMediaSessions(int page, int perPage) const
{
    std::scoped_lock lock(m_mutex);
    std::vector<json> out;
    if (!m_db) {
        return out;
    }
    const int safePage = page > 0 ? page : 1;
    const int safePerPage = perPage > 0 ? perPage : 50;
    const int offset = (safePage - 1) * safePerPage;

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "SELECT config_json FROM media_sessions ORDER BY created_at DESC LIMIT ? OFFSET ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return out;
    }
    StmtGuard guard(raw);
    sqlite3_bind_int(guard.stmt, 1, safePerPage);
    sqlite3_bind_int(guard.stmt, 2, offset);
    while (sqlite3_step(guard.stmt) == SQLITE_ROW) {
        auto parsed = json::parse(colText(guard.stmt, 0), nullptr, false);
        if (!parsed.is_discarded()) {
            out.push_back(std::move(parsed));
        }
    }
    return out;
}

std::optional<json> ManagementStore::updateMediaSession(const std::string& sessionId, const json& updates)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db || !updates.is_object()) {
        return std::nullopt;
    }
    json current;
    {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(m_db, "SELECT config_json FROM media_sessions WHERE id = ?;",
                               -1, &raw, nullptr) != SQLITE_OK) {
            return std::nullopt;
        }
        StmtGuard guard(raw);
        sqlite3_bind_text(guard.stmt, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
            return std::nullopt;
        }
        current = json::parse(colText(guard.stmt, 0), nullptr, false);
        if (current.is_discarded()) {
            return std::nullopt;
        }
    }

    for (const auto& [k, v] : updates.items()) {
        if (k != "_id") {
            current[k] = v;
        }
    }
    const std::string newName = current.value("name", "");
    const std::string serialized = current.dump();

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "UPDATE media_sessions SET name = ?, config_json = ? WHERE id = ?;",
                           -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, newName.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, serialized.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, sessionId.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE || sqlite3_changes(m_db) == 0) {
        return std::nullopt;
    }
    return current;
}

bool ManagementStore::deleteMediaSession(const std::string& sessionId)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db) {
        return false;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "DELETE FROM media_sessions WHERE id = ?;", -1, &raw, nullptr) != SQLITE_OK) {
        return false;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(guard.stmt) == SQLITE_DONE && sqlite3_changes(m_db) > 0;
}

// ---------- One-time MediaSession JWT JTIs ----------

bool ManagementStore::registerTokenJti(const ConsumedTokenRecord& rec)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db || rec.jti.empty() || rec.sessionId.empty()) {
        return false;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT INTO consumed_tokens (jti, session_id, user, role, host, secure, expires_at, consumed_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, 0);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return false;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, rec.jti.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, rec.sessionId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, rec.user.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, rec.role.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 5, rec.host.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(guard.stmt, 6, rec.secure ? 1 : 0);
    sqlite3_bind_int64(guard.stmt, 7, rec.expiresAtSec);
    return sqlite3_step(guard.stmt) == SQLITE_DONE;
}

std::optional<ConsumedTokenRecord> ManagementStore::consumeTokenJti(const std::string& jti,
                                                                    int64_t nowS)
{
    std::scoped_lock lock(m_mutex);
    if (!m_db || jti.empty()) {
        return std::nullopt;
    }
    const int64_t currentSec = nowS > 0 ? nowS : nowSec();
    ConsumedTokenRecord rec;
    {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(
                m_db,
                "SELECT jti, session_id, user, role, host, secure, expires_at, consumed_at "
                "FROM consumed_tokens WHERE jti = ?;",
                -1, &raw, nullptr) != SQLITE_OK) {
            return std::nullopt;
        }
        StmtGuard guard(raw);
        sqlite3_bind_text(guard.stmt, 1, jti.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
            return std::nullopt;
        }
        rec.jti = colText(guard.stmt, 0);
        rec.sessionId = colText(guard.stmt, 1);
        rec.user = colText(guard.stmt, 2);
        rec.role = colText(guard.stmt, 3);
        rec.host = colText(guard.stmt, 4);
        rec.secure = sqlite3_column_int(guard.stmt, 5) != 0;
        rec.expiresAtSec = sqlite3_column_int64(guard.stmt, 6);
        rec.consumedAtSec = sqlite3_column_int64(guard.stmt, 7);
    }
    if (rec.consumedAtSec != 0 || (rec.expiresAtSec > 0 && rec.expiresAtSec < currentSec)) {
        return std::nullopt;
    }

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "UPDATE consumed_tokens SET consumed_at = ? WHERE jti = ? AND consumed_at = 0;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_int64(guard.stmt, 1, currentSec);
    sqlite3_bind_text(guard.stmt, 2, jti.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE || sqlite3_changes(m_db) != 1) {
        return std::nullopt;
    }
    rec.consumedAtSec = currentSec;
    return rec;
}

} // namespace framedag_mgmt

// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "ManagementStore.h"

#include <chrono>
#include <iomanip>
#include <random>
#include <sstream>

#include <sqlite3.h>

namespace owt_mgmt {

namespace {

using json = nlohmann::json;

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    explicit StmtGuard(sqlite3_stmt* s = nullptr) : stmt(s) {}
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

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

ManagementStore::~ManagementStore()
{
    close();
}

std::string ManagementStore::generateId(const std::string& prefix)
{
    static thread_local std::mt19937_64 rng(std::random_device{}());
    std::ostringstream oss;
    oss << prefix << std::hex << std::setfill('0') << std::setw(12) << (rng() & 0xFFFFFFFFFFFFULL);
    return oss.str();
}

bool ManagementStore::execSql(const char* sql) const
{
    char* errmsg = nullptr;
    const int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, &errmsg);
    if (errmsg) {
        sqlite3_free(errmsg);
    }
    return rc == SQLITE_OK;
}

bool ManagementStore::open(const std::string& dbPath)
{
    std::lock_guard<std::mutex> lock(m_mutex);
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
        CREATE TABLE IF NOT EXISTS services (
            id TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            key TEXT NOT NULL
        );
        CREATE TABLE IF NOT EXISTS rooms (
            id TEXT PRIMARY KEY,
            service_id TEXT NOT NULL,
            name TEXT NOT NULL,
            config_json TEXT NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS tokens (
            id TEXT PRIMARY KEY,
            service_id TEXT NOT NULL,
            room_id TEXT NOT NULL,
            user TEXT NOT NULL,
            role TEXT NOT NULL,
            host TEXT NOT NULL,
            secure INTEGER NOT NULL DEFAULT 0,
            consumed INTEGER NOT NULL DEFAULT 0,
            created_at INTEGER NOT NULL
        );
    )";
    return execSql(schema);
}

void ManagementStore::close()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_db) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
}

void ManagementStore::ensureDefaultService(const std::string& id,
                                           const std::string& name,
                                           const std::string& key)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db) {
        return;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db,
                           "INSERT OR IGNORE INTO services (id, name, key) VALUES (?, ?, ?);",
                           -1, &raw, nullptr) != SQLITE_OK) {
        return;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(guard.stmt);
}

// ---------- Services ----------

std::optional<ServiceRecord> ManagementStore::createService(const std::string& name,
                                                            const std::string& key,
                                                            const std::string& preferredId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db || name.empty() || key.empty()) {
        return std::nullopt;
    }
    const std::string id = preferredId.empty() ? generateId("svc_") : preferredId;
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db,
                           "INSERT INTO services (id, name, key) VALUES (?, ?, ?);",
                           -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, key.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return std::nullopt;
    }
    return ServiceRecord{id, name, key};
}

std::optional<ServiceRecord> ManagementStore::getService(const std::string& id) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db) {
        return std::nullopt;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db,
                           "SELECT id, name, key FROM services WHERE id = ?;",
                           -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        return std::nullopt;
    }
    return ServiceRecord{colText(guard.stmt, 0), colText(guard.stmt, 1), colText(guard.stmt, 2)};
}

std::vector<ServiceRecord> ManagementStore::listServices() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<ServiceRecord> out;
    if (!m_db) {
        return out;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "SELECT id, name, key FROM services ORDER BY id;",
                           -1, &raw, nullptr) != SQLITE_OK) {
        return out;
    }
    StmtGuard guard(raw);
    while (sqlite3_step(guard.stmt) == SQLITE_ROW) {
        out.push_back(ServiceRecord{colText(guard.stmt, 0), colText(guard.stmt, 1), colText(guard.stmt, 2)});
    }
    return out;
}

bool ManagementStore::deleteService(const std::string& id)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db) {
        return false;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(m_db, "DELETE FROM services WHERE id = ?;", -1, &raw, nullptr) != SQLITE_OK) {
        return false;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(guard.stmt) == SQLITE_DONE && sqlite3_changes(m_db) > 0;
}

// ---------- Rooms ----------

json ManagementStore::defaultRoomConfig(const std::string& id,
                                        const std::string& name,
                                        const json& options)
{
    json room = {
        {"_id", id},
        {"name", name},
        {"inputLimit", -1},
        {"participantLimit", -1},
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
                room[k] = v;
            }
        }
    }
    room["_id"] = id;
    room["name"] = room.value("name", name);
    return room;
}

std::optional<json> ManagementStore::createRoom(const std::string& serviceId,
                                                const std::string& name,
                                                const json& options)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db || serviceId.empty() || name.empty()) {
        return std::nullopt;
    }
    const std::string id = generateId("room_");
    const json room = defaultRoomConfig(id, name, options);
    const std::string serialized = room.dump();

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT INTO rooms (id, service_id, name, config_json, created_at) VALUES (?, ?, ?, ?, ?);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, serviceId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, serialized.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(guard.stmt, 5, nowMs());
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return std::nullopt;
    }
    return room;
}

std::optional<json> ManagementStore::getRoom(const std::string& serviceId,
                                             const std::string& roomId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db) {
        return std::nullopt;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "SELECT config_json FROM rooms WHERE id = ? AND service_id = ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, roomId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, serviceId.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        return std::nullopt;
    }
    auto parsed = json::parse(colText(guard.stmt, 0), nullptr, false);
    if (parsed.is_discarded()) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<json> ManagementStore::getRoomById(const std::string& roomId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db) {
        return std::nullopt;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "SELECT config_json FROM rooms WHERE id = ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, roomId.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        return std::nullopt;
    }
    auto parsed = json::parse(colText(guard.stmt, 0), nullptr, false);
    if (parsed.is_discarded()) {
        return std::nullopt;
    }
    return parsed;
}

std::vector<json> ManagementStore::listRooms(const std::string& serviceId,
                                             int page,
                                             int perPage) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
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
            "SELECT config_json FROM rooms WHERE service_id = ? ORDER BY created_at DESC LIMIT ? OFFSET ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return out;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, serviceId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(guard.stmt, 2, safePerPage);
    sqlite3_bind_int(guard.stmt, 3, offset);
    while (sqlite3_step(guard.stmt) == SQLITE_ROW) {
        auto parsed = json::parse(colText(guard.stmt, 0), nullptr, false);
        if (!parsed.is_discarded()) {
            out.push_back(std::move(parsed));
        }
    }
    return out;
}

std::optional<json> ManagementStore::updateRoom(const std::string& serviceId,
                                                const std::string& roomId,
                                                const json& updates)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db || !updates.is_object()) {
        return std::nullopt;
    }
    json current;
    {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(
                m_db,
                "SELECT config_json FROM rooms WHERE id = ? AND service_id = ?;",
                -1, &raw, nullptr) != SQLITE_OK) {
            return std::nullopt;
        }
        StmtGuard guard(raw);
        sqlite3_bind_text(guard.stmt, 1, roomId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(guard.stmt, 2, serviceId.c_str(), -1, SQLITE_TRANSIENT);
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
    if (sqlite3_prepare_v2(
            m_db,
            "UPDATE rooms SET name = ?, config_json = ? WHERE id = ? AND service_id = ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, newName.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, serialized.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, roomId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, serviceId.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE || sqlite3_changes(m_db) == 0) {
        return std::nullopt;
    }
    return current;
}

bool ManagementStore::deleteRoom(const std::string& serviceId, const std::string& roomId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db) {
        return false;
    }
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "DELETE FROM rooms WHERE id = ? AND service_id = ?;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return false;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, roomId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, serviceId.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(guard.stmt) == SQLITE_DONE && sqlite3_changes(m_db) > 0;
}

// ---------- Tokens ----------

std::optional<std::string> ManagementStore::createToken(const TokenRecord& record)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db || record.roomId.empty() || record.user.empty()) {
        return std::nullopt;
    }
    const std::string id = record.id.empty() ? generateId("tok_") : record.id;
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "INSERT INTO tokens (id, service_id, room_id, user, role, host, secure, consumed, created_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, 0, ?);",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 2, record.serviceId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 3, record.roomId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 4, record.user.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 5, record.role.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(guard.stmt, 6, record.host.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(guard.stmt, 7, record.secure ? 1 : 0);
    sqlite3_bind_int64(guard.stmt, 8, record.createdAtMs > 0 ? record.createdAtMs : nowMs());
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        return std::nullopt;
    }
    return id;
}

std::optional<TokenRecord> ManagementStore::consumeToken(const std::string& tokenId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_db || tokenId.empty()) {
        return std::nullopt;
    }

    TokenRecord rec;
    {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(
                m_db,
                "SELECT id, service_id, room_id, user, role, host, secure, consumed, created_at "
                "FROM tokens WHERE id = ? AND consumed = 0;",
                -1, &raw, nullptr) != SQLITE_OK) {
            return std::nullopt;
        }
        StmtGuard guard(raw);
        sqlite3_bind_text(guard.stmt, 1, tokenId.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
            return std::nullopt;
        }
        rec.id = colText(guard.stmt, 0);
        rec.serviceId = colText(guard.stmt, 1);
        rec.roomId = colText(guard.stmt, 2);
        rec.user = colText(guard.stmt, 3);
        rec.role = colText(guard.stmt, 4);
        rec.host = colText(guard.stmt, 5);
        rec.secure = sqlite3_column_int(guard.stmt, 6) != 0;
        rec.consumed = true;
        rec.createdAtMs = sqlite3_column_int64(guard.stmt, 8);
    }

    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(
            m_db,
            "UPDATE tokens SET consumed = 1 WHERE id = ? AND consumed = 0;",
            -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    StmtGuard guard(raw);
    sqlite3_bind_text(guard.stmt, 1, tokenId.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE || sqlite3_changes(m_db) != 1) {
        return std::nullopt;
    }
    return rec;
}

} // namespace owt_mgmt

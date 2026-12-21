// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_MANAGEMENT_STORE_H_
#define OWT_MANAGEMENT_STORE_H_

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

struct sqlite3;

namespace owt_mgmt {

struct ServiceRecord {
    std::string id;
    std::string name;
    std::string key;
};

struct TokenRecord {
    std::string id;
    std::string serviceId;
    std::string roomId;
    std::string user;
    std::string role;
    std::string host;
    bool secure = false;
    bool consumed = false;
    int64_t createdAtMs = 0;
};

class ManagementStore {
public:
    ManagementStore() = default;
    ~ManagementStore();

    ManagementStore(const ManagementStore&) = delete;
    ManagementStore& operator=(const ManagementStore&) = delete;

    bool open(const std::string& dbPath);
    void close();

    void ensureDefaultService(const std::string& id,
                              const std::string& name,
                              const std::string& key);

    // Services CRUD
    std::optional<ServiceRecord> createService(const std::string& name,
                                               const std::string& key,
                                               const std::string& preferredId = "");
    std::optional<ServiceRecord> getService(const std::string& id) const;
    std::vector<ServiceRecord> listServices() const;
    bool deleteService(const std::string& id);

    // Rooms CRUD
    std::optional<nlohmann::json> createRoom(const std::string& serviceId,
                                             const std::string& name,
                                             const nlohmann::json& options = nlohmann::json::object());
    std::optional<nlohmann::json> getRoom(const std::string& serviceId,
                                          const std::string& roomId) const;
    std::optional<nlohmann::json> getRoomById(const std::string& roomId) const;
    std::vector<nlohmann::json> listRooms(const std::string& serviceId,
                                          int page = 1,
                                          int perPage = 50) const;
    std::optional<nlohmann::json> updateRoom(const std::string& serviceId,
                                             const std::string& roomId,
                                             const nlohmann::json& updates);
    bool deleteRoom(const std::string& serviceId, const std::string& roomId);

    // One-time tokens
    std::optional<std::string> createToken(const TokenRecord& record);
    std::optional<TokenRecord> consumeToken(const std::string& tokenId);

    static nlohmann::json defaultRoomConfig(const std::string& id,
                                            const std::string& name,
                                            const nlohmann::json& options);

private:
    static std::string generateId(const std::string& prefix);
    bool execSql(const char* sql) const;

    mutable std::mutex m_mutex;
    sqlite3* m_db = nullptr;
};

} // namespace owt_mgmt

#endif // OWT_MANAGEMENT_STORE_H_

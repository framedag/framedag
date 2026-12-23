// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_CLUSTER_SCHEDULER_H_
#define OWT_CLUSTER_SCHEDULER_H_

#include <chrono>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ClusterManagerConfig.h"
#include "cluster_manager.pb.h"

namespace owt_cluster {

struct WorkerEntry {
    std::string id;
    std::string purpose;
    owt::cluster_manager::WorkerInfo info;
    int state = 2; // 1 = initializing, 2 = in-service
    double load = 0.0;
    double maxLoad = 1.0;
    int missedHeartbeats = 0;
    std::unordered_set<std::string> tasks;
};

struct TaskReservation {
    std::string workerId;
    std::chrono::steady_clock::time_point expiresAt;
};

class ClusterScheduler {
public:
    explicit ClusterScheduler(ClusterManagerConfig config);

    [[nodiscard]] int join(const std::string& id,
             const std::string& purpose,
             const owt::cluster_manager::WorkerInfo& info);
    bool quit(const std::string& id);
    [[nodiscard]] bool keepAlive(const std::string& id);
    [[nodiscard]] bool reportLoad(const std::string& id, double load);
    [[nodiscard]] bool reportState(const std::string& id, int state);
    [[nodiscard]] bool pickUpTasks(const std::string& id, const std::vector<std::string>& tasks);
    [[nodiscard]] bool layDownTask(const std::string& id, const std::string& task);

    [[nodiscard]] std::optional<owt::cluster_manager::JoinInfo> schedule(
        const std::string& purpose,
        const std::string& task,
        const owt::cluster_manager::Preference& pref,
        int reserveTimeMs);
    [[nodiscard]] bool unschedule(const std::string& workerId, const std::string& task);

    [[nodiscard]] std::optional<owt::cluster_manager::JoinInfo> getWorkerAttr(const std::string& id) const;
    [[nodiscard]] std::vector<std::string> getWorkers(const std::string& purpose) const;
    [[nodiscard]] std::vector<std::string> getTasks(const std::string& workerId) const;
    [[nodiscard]] std::optional<std::string> getScheduled(const std::string& purpose,
                                            const std::string& task) const;

    [[nodiscard]] std::vector<std::string> checkAliveTick();

private:
    struct StrategyState {
        std::string lastUsed;
        std::string roundRobinLast;
        std::unordered_map<std::string, int> currentWeights;
    };

    static bool matchesPreference(const WorkerEntry& w,
                                  const owt::cluster_manager::Preference& pref);
    static owt::cluster_manager::JoinInfo toJoinInfo(const WorkerEntry& w);
    static std::string taskKey(const std::string& purpose, const std::string& task);

    std::string selectWorker(const std::string& purpose,
                             const std::vector<const WorkerEntry*>& candidates);
    std::string strategyForPurpose(const std::string& purpose) const;
    void purgeExpiredReservationsLocked();
    void removeWorkerLocked(const std::string& id);

    ClusterManagerConfig m_config;
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, WorkerEntry> m_workers;
    std::unordered_map<std::string, TaskReservation> m_reservations;
    std::unordered_map<std::string, StrategyState> m_strategyStates;
    std::mt19937 m_rng;
};

} // namespace owt_cluster

#endif // OWT_CLUSTER_SCHEDULER_H_

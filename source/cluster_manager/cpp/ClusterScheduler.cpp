// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "ClusterScheduler.h"

#include <algorithm>
#include <limits>

namespace owt_cluster {

namespace {

template <typename RepeatedField>
bool containsAll(const RepeatedField& pool, const RepeatedField& required)
{
    for (const auto& req : required) {
        bool found = false;
        for (const auto& item : pool) {
            if (item == req) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

template <typename RepeatedField>
bool containsOne(const RepeatedField& pool, const std::string& value)
{
    for (const auto& item : pool) {
        if (item == value) {
            return true;
        }
    }
    return false;
}

} // namespace

ClusterScheduler::ClusterScheduler(ClusterManagerConfig config)
    : m_config(std::move(config))
    , m_rng(std::random_device{}())
{
}

std::string ClusterScheduler::taskKey(const std::string& purpose, const std::string& task)
{
    return purpose + "\n" + task;
}

std::string ClusterScheduler::strategyForPurpose(const std::string& purpose) const
{
    auto it = m_config.strategies.find(purpose);
    if (it != m_config.strategies.end()) {
        return it->second;
    }
    auto git = m_config.strategies.find("general");
    if (git != m_config.strategies.end()) {
        return git->second;
    }
    return "least-used";
}

owt::cluster_manager::JoinInfo ClusterScheduler::toJoinInfo(const WorkerEntry& w)
{
    owt::cluster_manager::JoinInfo out;
    out.set_id(w.id);
    out.set_purpose(w.purpose);
    *out.mutable_info() = w.info;
    out.mutable_info()->set_load(w.load);
    out.mutable_info()->set_maxload(w.maxLoad);
    out.mutable_info()->set_state(w.state);
    return out;
}

bool ClusterScheduler::matchesPreference(const WorkerEntry& w,
                                         const owt::cluster_manager::Preference& pref)
{
    if (w.state != 2) {
        return false;
    }
    if (w.load >= w.maxLoad) {
        return false;
    }
    const auto& cap = w.info.capacity();
    if (pref.has_region() && !pref.region().empty() && cap.regions_size() > 0) {
        if (!containsOne(cap.regions(), pref.region())) {
            return false;
        }
    }
    if (pref.has_isp() && !pref.isp().empty() && cap.isps_size() > 0) {
        if (!containsOne(cap.isps(), pref.isp())) {
            return false;
        }
    }
    if (pref.has_video() && cap.has_video()) {
        const auto& pv = pref.video();
        const auto& cv = cap.video();
        if (pv.decode_size() > 0 && !containsAll(cv.decode(), pv.decode())) {
            return false;
        }
        if (pv.encode_size() > 0 && !containsAll(cv.encode(), pv.encode())) {
            return false;
        }
    }
    return true;
}

void ClusterScheduler::purgeExpiredReservationsLocked()
{
    const auto now = std::chrono::steady_clock::now();
    for (auto it = m_reservations.begin(); it != m_reservations.end();) {
        if (it->second.expiresAt <= now || m_workers.count(it->second.workerId) == 0) {
            it = m_reservations.erase(it);
        } else {
            ++it;
        }
    }
}

void ClusterScheduler::removeWorkerLocked(const std::string& id)
{
    m_workers.erase(id);
    for (auto it = m_reservations.begin(); it != m_reservations.end();) {
        if (it->second.workerId == id) {
            it = m_reservations.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [purpose, state] : m_strategyStates) {
        (void)purpose;
        state.currentWeights.erase(id);
        if (state.lastUsed == id) {
            state.lastUsed.clear();
        }
        if (state.roundRobinLast == id) {
            state.roundRobinLast.clear();
        }
    }
}

int ClusterScheduler::join(const std::string& id,
                           const std::string& purpose,
                           const owt::cluster_manager::WorkerInfo& info)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    WorkerEntry entry;
    entry.id = id;
    entry.purpose = purpose;
    entry.info = info;
    entry.maxLoad = info.maxload() > 0.0 ? info.maxload() : 1.0;
    entry.load = info.has_load() ? info.load() : 0.0;
    entry.state = info.has_state() && info.state() > 0 ? info.state() : 2;
    entry.missedHeartbeats = 0;
    m_workers[id] = std::move(entry);
    return m_workers[id].state;
}

bool ClusterScheduler::quit(const std::string& id)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_workers.count(id) == 0) {
        return false;
    }
    removeWorkerLocked(id);
    return true;
}

bool ClusterScheduler::keepAlive(const std::string& id)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_workers.find(id);
    if (it == m_workers.end()) {
        return false;
    }
    it->second.missedHeartbeats = 0;
    return true;
}

bool ClusterScheduler::reportLoad(const std::string& id, double load)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_workers.find(id);
    if (it == m_workers.end()) {
        return false;
    }
    it->second.load = load;
    it->second.info.set_load(load);
    return true;
}

bool ClusterScheduler::reportState(const std::string& id, int state)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_workers.find(id);
    if (it == m_workers.end()) {
        return false;
    }
    it->second.state = state;
    it->second.info.set_state(state);
    return true;
}

bool ClusterScheduler::pickUpTasks(const std::string& id, const std::vector<std::string>& tasks)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_workers.find(id);
    if (it == m_workers.end()) {
        return false;
    }
    for (const auto& t : tasks) {
        it->second.tasks.insert(t);
        m_reservations.erase(taskKey(it->second.purpose, t));
    }
    return true;
}

bool ClusterScheduler::layDownTask(const std::string& id, const std::string& task)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_workers.find(id);
    if (it == m_workers.end()) {
        return false;
    }
    it->second.tasks.erase(task);
    const std::string key = taskKey(it->second.purpose, task);
    auto rit = m_reservations.find(key);
    if (rit != m_reservations.end() && rit->second.workerId == id) {
        m_reservations.erase(rit);
    }
    return true;
}

std::string ClusterScheduler::selectWorker(const std::string& purpose,
                                           const std::vector<const WorkerEntry*>& candidates)
{
    if (candidates.empty()) {
        return "";
    }
    const std::string strategy = strategyForPurpose(purpose);
    auto& state = m_strategyStates[purpose];

    if (strategy == "most-used") {
        const WorkerEntry* best = candidates.front();
        for (const auto* w : candidates) {
            if (w->load > best->load || (w->load == best->load && w->id < best->id)) {
                best = w;
            }
        }
        return best->id;
    }

    if (strategy == "last-used") {
        if (!state.lastUsed.empty()) {
            for (const auto* w : candidates) {
                if (w->id == state.lastUsed) {
                    return w->id;
                }
            }
        }
        state.lastUsed = candidates.front()->id;
        return state.lastUsed;
    }

    if (strategy == "round-robin") {
        std::vector<std::string> sortedIds;
        sortedIds.reserve(candidates.size());
        for (const auto* w : candidates) {
            sortedIds.push_back(w->id);
        }
        std::sort(sortedIds.begin(), sortedIds.end());
        auto it = std::find(sortedIds.begin(), sortedIds.end(), state.roundRobinLast);
        if (it == sortedIds.end() || std::next(it) == sortedIds.end()) {
            state.roundRobinLast = sortedIds.front();
        } else {
            state.roundRobinLast = *std::next(it);
        }
        return state.roundRobinLast;
    }

    if (strategy == "randomly-pick") {
        std::uniform_int_distribution<size_t> dist(0, candidates.size() - 1);
        return candidates[dist(m_rng)]->id;
    }

    if (strategy == "weight-robin") {
        int totalWeight = 0;
        std::string bestId;
        int bestCurWeight = std::numeric_limits<int>::min();
        for (const auto* w : candidates) {
            const int weight = std::max(1, static_cast<int>((w->maxLoad - w->load) * 100.0));
            int& cur = state.currentWeights[w->id];
            cur += weight;
            totalWeight += weight;
            if (cur > bestCurWeight) {
                bestCurWeight = cur;
                bestId = w->id;
            }
        }
        state.currentWeights[bestId] -= totalWeight;
        return bestId;
    }

    // Default: least-used
    const WorkerEntry* best = candidates.front();
    for (const auto* w : candidates) {
        if (w->load < best->load || (w->load == best->load && w->id < best->id)) {
            best = w;
        }
    }
    return best->id;
}

std::optional<owt::cluster_manager::JoinInfo> ClusterScheduler::schedule(
    const std::string& purpose,
    const std::string& task,
    const owt::cluster_manager::Preference& pref,
    int reserveTimeMs)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    purgeExpiredReservationsLocked();

    if (!task.empty()) {
        // 1. Check if an alive worker already picked up this task.
        for (const auto& [id, w] : m_workers) {
            (void)id;
            if (w.purpose == purpose && w.tasks.count(task) > 0) {
                return toJoinInfo(w);
            }
        }
        // 2. Check unexpired reservation.
        const std::string key = taskKey(purpose, task);
        auto rit = m_reservations.find(key);
        if (rit != m_reservations.end()) {
            auto wit = m_workers.find(rit->second.workerId);
            if (wit != m_workers.end() && wit->second.purpose == purpose) {
                return toJoinInfo(wit->second);
            }
        }
    }

    // 3. Collect matching candidates.
    std::vector<const WorkerEntry*> candidates;
    for (const auto& [id, w] : m_workers) {
        (void)id;
        if (w.purpose == purpose && matchesPreference(w, pref)) {
            candidates.push_back(&w);
        }
    }
    if (candidates.empty()) {
        return std::nullopt;
    }

    std::string chosenId = selectWorker(purpose, candidates);
    auto wit = m_workers.find(chosenId);
    if (wit == m_workers.end()) {
        return std::nullopt;
    }

    if (!task.empty()) {
        const int ttl = reserveTimeMs > 0 ? reserveTimeMs : m_config.scheduleReserveTimeMs;
        m_reservations[taskKey(purpose, task)] = TaskReservation{
            chosenId,
            std::chrono::steady_clock::now() + std::chrono::milliseconds(ttl)
        };
    }

    return toJoinInfo(wit->second);
}

bool ClusterScheduler::unschedule(const std::string& workerId, const std::string& task)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto wit = m_workers.find(workerId);
    if (wit == m_workers.end()) {
        return false;
    }
    wit->second.tasks.erase(task);
    m_reservations.erase(taskKey(wit->second.purpose, task));
    return true;
}

std::optional<owt::cluster_manager::JoinInfo> ClusterScheduler::getWorkerAttr(
    const std::string& id) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_workers.find(id);
    if (it == m_workers.end()) {
        return std::nullopt;
    }
    return toJoinInfo(it->second);
}

std::vector<std::string> ClusterScheduler::getWorkers(const std::string& purpose) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string> result;
    for (const auto& [id, w] : m_workers) {
        if (purpose.empty() || w.purpose == purpose) {
            result.push_back(id);
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<std::string> ClusterScheduler::getTasks(const std::string& workerId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string> result;
    auto it = m_workers.find(workerId);
    if (it == m_workers.end()) {
        return result;
    }
    result.assign(it->second.tasks.begin(), it->second.tasks.end());
    std::sort(result.begin(), result.end());
    return result;
}

std::optional<std::string> ClusterScheduler::getScheduled(const std::string& purpose,
                                                          const std::string& task) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto now = std::chrono::steady_clock::now();
    for (const auto& [id, w] : m_workers) {
        if (w.purpose == purpose && w.tasks.count(task) > 0) {
            return id;
        }
    }
    const std::string key = taskKey(purpose, task);
    auto rit = m_reservations.find(key);
    if (rit != m_reservations.end() && rit->second.expiresAt > now) {
        auto wit = m_workers.find(rit->second.workerId);
        if (wit != m_workers.end() && wit->second.purpose == purpose) {
            return rit->second.workerId;
        }
    }
    return std::nullopt;
}

std::vector<std::string> ClusterScheduler::checkAliveTick()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    purgeExpiredReservationsLocked();

    std::vector<std::string> evicted;
    for (auto& [id, w] : m_workers) {
        w.missedHeartbeats += 1;
        if (w.missedHeartbeats > m_config.checkAliveCount) {
            evicted.push_back(id);
        }
    }
    for (const auto& id : evicted) {
        removeWorkerLocked(id);
    }
    return evicted;
}

} // namespace owt_cluster

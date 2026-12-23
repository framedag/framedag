// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "ClusterManagerService.h"

#include <algorithm>
#include <chrono>
#include <vector>

namespace framedag_cluster {

DEFINE_LOGGER(ClusterManagerService, "framedag.ClusterManagerService");

ClusterManagerService::ClusterManagerService(ClusterManagerConfig config)
    : m_config(std::move(config))
    , m_scheduler(std::make_unique<ClusterScheduler>(m_config))
{
    m_watchdogThread = std::jthread(&ClusterManagerService::watchdogLoop, this);
    ELOG_INFO("ClusterManagerService started (checkAlive=%dms x %d)",
              m_config.checkAlivePeriodMs, m_config.checkAliveCount);
}

ClusterManagerService::~ClusterManagerService()
{
    shutdown();
}

void ClusterManagerService::shutdown()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    m_watchdogCv.notify_all();
    if (m_watchdogThread.joinable()) {
        m_watchdogThread.join();
    }
}

void ClusterManagerService::watchdogLoop()
{
    const auto period = std::chrono::milliseconds{std::max(10, m_config.checkAlivePeriodMs)};
    while (m_running.load(std::memory_order_acquire)) {
        {
            std::unique_lock<std::mutex> lock(m_watchdogMutex);
            m_watchdogCv.wait_for(lock, period, [this] {
                return !m_running.load(std::memory_order_acquire);
            });
        }
        if (!m_running.load(std::memory_order_acquire)) {
            break;
        }
        const auto evicted = m_scheduler->checkAliveTick();
        for (const auto& id : evicted) {
            ELOG_WARN("Worker evicted due to missed heartbeats: %s", id.c_str());
        }
    }
}

grpc::Status ClusterManagerService::Join(grpc::ServerContext* /*context*/,
                                         const framedag::cluster_manager::JoinInfo* request,
                                         framedag::cluster_manager::JoinReply* response)
{
    if (request->id().empty()) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "worker id is required");
    }
    const std::string purpose = request->has_purpose() ? request->purpose() : "";
    const int state = m_scheduler->join(request->id(), purpose, request->info());
    response->set_state(state);
    ELOG_INFO("Worker joined: id=%s purpose=%s ip=%s grpcPort=%d",
              request->id().c_str(), purpose.c_str(),
              request->info().ip().c_str(), request->info().grpcport());
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::Quit(grpc::ServerContext* /*context*/,
                                         const framedag::cluster_manager::TaskRequest* request,
                                         framedag::SimpleReply* response)
{
    m_scheduler->quit(request->id());
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::KeepAlive(grpc::ServerContext* /*context*/,
                                              const framedag::cluster_manager::TaskRequest* request,
                                              framedag::SimpleReply* response)
{
    if (!m_scheduler->keepAlive(request->id())) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "worker not registered");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::ReportLoad(grpc::ServerContext* /*context*/,
                                               const framedag::cluster_manager::ReportRequest* request,
                                               framedag::SimpleReply* response)
{
    const double load = request->has_load() ? request->load() : 0.0;
    if (!m_scheduler->reportLoad(request->id(), load)) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "worker not registered");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::ReportState(grpc::ServerContext* /*context*/,
                                                const framedag::cluster_manager::ReportRequest* request,
                                                framedag::SimpleReply* response)
{
    const int state = request->has_state() ? request->state() : 2;
    if (!m_scheduler->reportState(request->id(), state)) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "worker not registered");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::PickUpTasks(grpc::ServerContext* /*context*/,
                                                const framedag::cluster_manager::TaskRequest* request,
                                                framedag::SimpleReply* response)
{
    std::vector<std::string> tasks;
    tasks.reserve(static_cast<size_t>(request->tasks_size()) + 1);
    for (const auto& t : request->tasks()) {
        tasks.push_back(t);
    }
    if (request->has_task() && !request->task().empty()) {
        tasks.push_back(request->task());
    }
    if (!m_scheduler->pickUpTasks(request->id(), tasks)) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "worker not registered");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::LayDownTask(grpc::ServerContext* /*context*/,
                                                const framedag::cluster_manager::TaskRequest* request,
                                                framedag::SimpleReply* response)
{
    const std::string task = request->has_task() ? request->task() : "";
    if (!m_scheduler->layDownTask(request->id(), task)) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "worker not registered");
    }
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::Schedule(grpc::ServerContext* /*context*/,
                                             const framedag::cluster_manager::ScheduleRequest* request,
                                             framedag::cluster_manager::JoinInfo* response)
{
    auto worker = m_scheduler->schedule(
        request->purpose(), request->task(), request->preference(), request->reservetime());
    if (!worker) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND,
                            "no eligible worker for purpose: " + request->purpose());
    }
    *response = std::move(*worker);
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::Unschedule(grpc::ServerContext* /*context*/,
                                               const framedag::cluster_manager::TaskRequest* request,
                                               framedag::SimpleReply* response)
{
    const std::string task = request->has_task() ? request->task() : "";
    [[maybe_unused]] const bool removed = m_scheduler->unschedule(request->id(), task);
    response->set_message("ok");
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::GetWorkerAttr(grpc::ServerContext* /*context*/,
                                                  const framedag::cluster_manager::TaskRequest* request,
                                                  framedag::cluster_manager::JoinInfo* response)
{
    auto worker = m_scheduler->getWorkerAttr(request->id());
    if (!worker) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "worker not found");
    }
    *response = std::move(*worker);
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::GetWorkers(grpc::ServerContext* /*context*/,
                                               const framedag::cluster_manager::TaskRequest* request,
                                               framedag::cluster_manager::ListReply* response)
{
    const std::string purpose = request->has_purpose() ? request->purpose() : "";
    for (const auto& id : m_scheduler->getWorkers(purpose)) {
        response->add_list(id);
    }
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::GetTasks(grpc::ServerContext* /*context*/,
                                             const framedag::cluster_manager::TaskRequest* request,
                                             framedag::cluster_manager::ListReply* response)
{
    for (const auto& t : m_scheduler->getTasks(request->id())) {
        response->add_list(t);
    }
    return grpc::Status::OK;
}

grpc::Status ClusterManagerService::GetScheduled(grpc::ServerContext* /*context*/,
                                                 const framedag::cluster_manager::TaskRequest* request,
                                                 framedag::SimpleReply* response)
{
    const std::string purpose = request->has_purpose() ? request->purpose() : "";
    const std::string task = request->has_task() ? request->task() : "";
    auto workerId = m_scheduler->getScheduled(purpose, task);
    if (!workerId) {
        return grpc::Status(grpc::StatusCode::NOT_FOUND, "task not scheduled");
    }
    response->set_message(*workerId);
    return grpc::Status::OK;
}

} // namespace framedag_cluster

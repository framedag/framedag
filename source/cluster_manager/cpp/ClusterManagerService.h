// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_CLUSTER_MANAGER_SERVICE_H_
#define FRAMEDAG_CLUSTER_MANAGER_SERVICE_H_

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include <grpcpp/grpcpp.h>

#include <logger.h>

#include "ClusterManagerConfig.h"
#include "ClusterScheduler.h"
#include "cluster_manager.grpc.pb.h"

namespace framedag_cluster {

class ClusterManagerService final : public framedag::cluster_manager::ClusterManager::Service {
    DECLARE_LOGGER();

public:
    explicit ClusterManagerService(ClusterManagerConfig config);
    ~ClusterManagerService() override;

    ClusterManagerService(const ClusterManagerService&) = delete;
    ClusterManagerService& operator=(const ClusterManagerService&) = delete;
    ClusterManagerService(ClusterManagerService&&) = delete;
    ClusterManagerService& operator=(ClusterManagerService&&) = delete;

    void shutdown();

    // All 13 RPCs from framedag.cluster_manager.ClusterManager
    grpc::Status Join(grpc::ServerContext* context,
                      const framedag::cluster_manager::JoinInfo* request,
                      framedag::cluster_manager::JoinReply* response) override;
    grpc::Status Quit(grpc::ServerContext* context,
                      const framedag::cluster_manager::TaskRequest* request,
                      framedag::SimpleReply* response) override;
    grpc::Status KeepAlive(grpc::ServerContext* context,
                           const framedag::cluster_manager::TaskRequest* request,
                           framedag::SimpleReply* response) override;
    grpc::Status ReportLoad(grpc::ServerContext* context,
                            const framedag::cluster_manager::ReportRequest* request,
                            framedag::SimpleReply* response) override;
    grpc::Status ReportState(grpc::ServerContext* context,
                             const framedag::cluster_manager::ReportRequest* request,
                             framedag::SimpleReply* response) override;
    grpc::Status PickUpTasks(grpc::ServerContext* context,
                             const framedag::cluster_manager::TaskRequest* request,
                             framedag::SimpleReply* response) override;
    grpc::Status LayDownTask(grpc::ServerContext* context,
                             const framedag::cluster_manager::TaskRequest* request,
                             framedag::SimpleReply* response) override;
    grpc::Status Schedule(grpc::ServerContext* context,
                          const framedag::cluster_manager::ScheduleRequest* request,
                          framedag::cluster_manager::JoinInfo* response) override;
    grpc::Status Unschedule(grpc::ServerContext* context,
                            const framedag::cluster_manager::TaskRequest* request,
                            framedag::SimpleReply* response) override;
    grpc::Status GetWorkerAttr(grpc::ServerContext* context,
                               const framedag::cluster_manager::TaskRequest* request,
                               framedag::cluster_manager::JoinInfo* response) override;
    grpc::Status GetWorkers(grpc::ServerContext* context,
                            const framedag::cluster_manager::TaskRequest* request,
                            framedag::cluster_manager::ListReply* response) override;
    grpc::Status GetTasks(grpc::ServerContext* context,
                          const framedag::cluster_manager::TaskRequest* request,
                          framedag::cluster_manager::ListReply* response) override;
    grpc::Status GetScheduled(grpc::ServerContext* context,
                              const framedag::cluster_manager::TaskRequest* request,
                              framedag::SimpleReply* response) override;

private:
    void watchdogLoop();

    ClusterManagerConfig m_config;
    std::unique_ptr<ClusterScheduler> m_scheduler;
    std::atomic<bool> m_running{true};
    std::mutex m_watchdogMutex;
    std::condition_variable m_watchdogCv;
    std::jthread m_watchdogThread;
};

} // namespace framedag_cluster

#endif // FRAMEDAG_CLUSTER_MANAGER_SERVICE_H_

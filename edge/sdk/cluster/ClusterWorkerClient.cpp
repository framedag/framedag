// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "ClusterWorkerClient.h"

#include <algorithm>
#include <chrono>

using namespace std::chrono_literals;

namespace framedag_cluster {

DEFINE_LOGGER(ClusterWorkerClient, "framedag.ClusterWorkerClient");

ClusterWorkerClient::ClusterWorkerClient(Config config)
    : m_config(std::move(config))
{
}

ClusterWorkerClient::~ClusterWorkerClient()
{
    stop();
}

bool ClusterWorkerClient::start(std::string* errorOut)
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return m_joined.load(std::memory_order_acquire);
    }
    if (m_config.clusterManagerAddress.empty()) {
        if (errorOut) *errorOut = "cluster manager address is empty";
        m_running.store(false, std::memory_order_release);
        return false;
    }

    m_channel = grpc::CreateChannel(
        m_config.clusterManagerAddress, grpc::InsecureChannelCredentials());
    m_stub = framedag::cluster_manager::ClusterManager::NewStub(m_channel);

    const bool joined = sendJoin(errorOut);
    m_joined.store(joined, std::memory_order_release);

    m_heartbeatThread = std::jthread(&ClusterWorkerClient::heartbeatLoop, this);
    return joined;
}

void ClusterWorkerClient::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    m_cv.notify_all();
    if (m_heartbeatThread.joinable()) {
        m_heartbeatThread.join();
    }
    if (m_joined.exchange(false, std::memory_order_acq_rel)) {
        sendQuit();
    }
    m_stub.reset();
    m_channel.reset();
}

bool ClusterWorkerClient::sendJoin(std::string* errorOut)
{
    if (!m_stub) {
        if (errorOut) *errorOut = "stub not initialized";
        return false;
    }
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() + 2s);
    framedag::cluster_manager::JoinInfo req;
    req.set_id(m_config.workerId);
    req.set_purpose(m_config.purpose);
    auto* info = req.mutable_info();
    info->set_ip(m_config.ip);
    info->set_grpcport(m_config.grpcPort);
    info->set_port(m_config.port);
    info->set_ssl(m_config.ssl);
    info->set_maxload(m_config.maxLoad);
    info->set_load(m_config.loadProvider ? m_config.loadProvider() : 0.0);
    info->set_state(2);

    framedag::cluster_manager::JoinReply rep;
    const auto st = m_stub->Join(&ctx, req, &rep);
    if (!st.ok()) {
        if (errorOut) *errorOut = st.error_message();
        return false;
    }
    return true;
}

bool ClusterWorkerClient::sendKeepAlive()
{
    if (!m_stub) {
        return false;
    }
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() + 2s);
    framedag::cluster_manager::TaskRequest req;
    req.set_id(m_config.workerId);
    framedag::SimpleReply rep;
    return m_stub->KeepAlive(&ctx, req, &rep).ok();
}

void ClusterWorkerClient::sendReportLoad(double load)
{
    if (!m_stub) {
        return;
    }
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() + 2s);
    framedag::cluster_manager::ReportRequest req;
    req.set_id(m_config.workerId);
    req.set_load(std::clamp(load, 0.0, 1.0));
    framedag::SimpleReply rep;
    (void)m_stub->ReportLoad(&ctx, req, &rep);
}

void ClusterWorkerClient::sendQuit()
{
    if (!m_stub) {
        return;
    }
    grpc::ClientContext ctx;
    ctx.set_deadline(std::chrono::system_clock::now() + 2s);
    framedag::cluster_manager::TaskRequest req;
    req.set_id(m_config.workerId);
    framedag::SimpleReply rep;
    (void)m_stub->Quit(&ctx, req, &rep);
}

void ClusterWorkerClient::heartbeatLoop()
{
    const auto interval = std::chrono::milliseconds{std::max(20, m_config.heartbeatIntervalMs)};
    while (m_running.load(std::memory_order_acquire)) {
        {
            std::unique_lock<std::mutex> lock(m_cvMutex);
            m_cv.wait_for(lock, interval, [this] {
                return !m_running.load(std::memory_order_acquire);
            });
        }
        if (!m_running.load(std::memory_order_acquire)) {
            break;
        }
        if (!sendKeepAlive()) {
            ELOG_WARN("KeepAlive failed for worker=%s (%s), attempting auto-rejoin",
                      m_config.workerId.c_str(), m_config.purpose.c_str());
            std::string err;
            if (sendJoin(&err)) {
                m_joined.store(true, std::memory_order_release);
                m_rejoinCount.fetch_add(1, std::memory_order_relaxed);
                ELOG_INFO("Worker auto-rejoined cluster: id=%s purpose=%s",
                          m_config.workerId.c_str(), m_config.purpose.c_str());
            } else {
                m_joined.store(false, std::memory_order_release);
            }
            continue;
        }
        m_joined.store(true, std::memory_order_release);
        if (m_config.loadProvider) {
            sendReportLoad(m_config.loadProvider());
        }
    }
}

} // namespace framedag_cluster

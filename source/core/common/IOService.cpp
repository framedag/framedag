// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "IOService.h"

#include <mutex>
#include <vector>

namespace owt_base {

static constexpr uint32_t kServiceNum = 4;
static std::mutex g_serviceMutex;
static std::vector<std::shared_ptr<IOService>> g_services;
static std::atomic<size_t> g_nextService{0};

IOService::IOService()
    : m_count(0)
    , m_service()
    , m_work(boost::asio::make_work_guard(m_service))
    , m_thread([this]() { m_service.run(); })
{
}

IOService::~IOService()
{
    m_work.reset();
    m_service.stop();
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void IOService::post(std::function<void()> task)
{
    m_count.fetch_add(1, std::memory_order_relaxed);
    boost::asio::post(m_service, [this, task = std::move(task)]() {
        task();
        m_count.fetch_sub(1, std::memory_order_relaxed);
    });
}

std::shared_ptr<IOService> getIOService()
{
    std::lock_guard<std::mutex> lock(g_serviceMutex);
    if (g_services.empty()) {
        g_services.reserve(kServiceNum);
        for (size_t i = 0; i < kServiceNum; ++i) {
            g_services.push_back(std::make_shared<IOService>());
        }
    }
    const size_t idx = g_nextService.fetch_add(1, std::memory_order_relaxed) % g_services.size();
    return g_services[idx];
}

} /* namespace owt_base */

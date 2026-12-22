// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "IOService.h"

#include <cstddef>
#include <future>
#include <mutex>
#include <vector>

#include <boost/asio/dispatch.hpp>
#include <boost/asio/post.hpp>

namespace owt_base {

namespace {

constexpr uint32_t kServiceNum = 4;

struct CountGuard {
    std::atomic<int>& count;
    explicit CountGuard(std::atomic<int>& c) noexcept : count(c) {}
    ~CountGuard() noexcept { count.fetch_sub(1, std::memory_order_relaxed); }
};

struct ServicePool {
    std::mutex mutex;
    std::vector<std::shared_ptr<IOService>> services;
    std::atomic<size_t> nextIndex{0};
};

ServicePool& servicePool()
{
    static ServicePool pool;
    return pool;
}

} // namespace

IOService::IOService()
    : m_work(boost::asio::make_work_guard(m_service))
    , m_thread([this]() {
        m_threadId.store(std::this_thread::get_id(), std::memory_order_release);
        m_service.run();
    })
{
}

IOService::~IOService()
{
    m_work.reset();
    m_service.stop();
    if (m_thread.joinable()) {
        if (isCurrentThread()) {
            m_thread.detach();
        } else {
            m_thread.join();
        }
    }
}

bool IOService::isCurrentThread() const noexcept
{
    const auto tid = m_threadId.load(std::memory_order_acquire);
    return tid != std::thread::id{} && tid == std::this_thread::get_id();
}

void IOService::post(std::function<void()> task)
{
    if (!task) {
        return;
    }
    m_count.fetch_add(1, std::memory_order_relaxed);
    boost::asio::post(m_service, [this, task = std::move(task)]() mutable {
        CountGuard guard(m_count);
        task();
    });
}

void IOService::dispatch(std::function<void()> task)
{
    if (!task) {
        return;
    }
    if (isCurrentThread()) {
        task();
        return;
    }
    post(std::move(task));
}

void IOService::sync(std::function<void()> task)
{
    if (!task) {
        return;
    }
    if (isCurrentThread()) {
        task();
        return;
    }
    std::promise<void> done;
    auto fut = done.get_future();
    post([task = std::move(task), &done]() mutable {
        try {
            task();
            done.set_value();
        } catch (...) {
            done.set_exception(std::current_exception());
        }
    });
    fut.get();
}

std::shared_ptr<IOService> getIOService()
{
    auto& pool = servicePool();
    std::lock_guard<std::mutex> lock(pool.mutex);
    if (pool.services.empty()) {
        pool.services.reserve(kServiceNum);
        for (size_t i = 0; i < kServiceNum; ++i) {
            pool.services.push_back(std::make_shared<IOService>());
        }
    }
    const size_t idx = pool.nextIndex.fetch_add(1, std::memory_order_relaxed) % pool.services.size();
    return pool.services[idx];
}

} // namespace owt_base

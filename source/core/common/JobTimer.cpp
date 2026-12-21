// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "JobTimer.h"

#include <algorithm>
#include <thread>
#include <unordered_map>
#include <vector>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>

namespace {

// Global thread for timing.
class IOServiceThread {
public:
    IOServiceThread()
        : m_service{}
        , m_work{boost::asio::make_work_guard(m_service)}
        , m_thread{[this]() { m_service.run(); }}
    {
    }

    ~IOServiceThread()
    {
        m_work.reset();
        m_service.stop();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    boost::asio::io_context& service()
    {
        return m_service;
    }

private:
    boost::asio::io_context m_service;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> m_work;
    std::thread m_thread;
};

std::unique_ptr<IOServiceThread> g_timingThread;
std::once_flag g_startOnce;

void startTimingThread()
{
    g_timingThread = std::make_unique<IOServiceThread>();
}

} // namespace

JobTimer::JobTimer(unsigned int frequency, JobTimerListener* listener)
    : m_isClosing(false)
    , m_isRunning(false)
    , m_interval(std::max(1u, 1000u / std::max(1u, frequency)))
    , m_listener(listener)
{
    std::call_once(g_startOnce, startTimingThread);
    m_timer = std::make_unique<boost::asio::steady_timer>(
        g_timingThread->service(), m_interval);
    m_timer->async_wait([this](const boost::system::error_code& ec) {
        onTimeout(ec);
    });
}

JobTimer::~JobTimer()
{
    stop();
}

void JobTimer::start()
{
    m_isRunning.store(true, std::memory_order_relaxed);
}

void JobTimer::stop()
{
    m_isClosing.store(true, std::memory_order_release);
    m_isRunning.store(false, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(m_timerMutex);
    if (m_timer) {
        boost::system::error_code ec;
        m_timer->cancel(ec);
    }
}

void JobTimer::scheduleNext()
{
    std::lock_guard<std::mutex> lock(m_timerMutex);
    if (!m_timer || m_isClosing.load(std::memory_order_acquire)) {
        return;
    }
    m_timer->expires_at(m_timer->expiry() + m_interval);
    m_timer->async_wait([this](const boost::system::error_code& ec) {
        onTimeout(ec);
    });
}

void JobTimer::onTimeout(const boost::system::error_code& ec)
{
    if (ec || m_isClosing.load(std::memory_order_acquire)) {
        return;
    }
    scheduleNext();
    handleJob();
}

void JobTimer::handleJob()
{
    if (m_listener) {
        m_listener->onTimeout();
    }
}

SharedJobTimer::SharedJobTimer(unsigned int frequency)
    : m_jobTimer(frequency, this)
{
    m_jobTimer.start();
}

SharedJobTimer::~SharedJobTimer()
{
    m_jobTimer.stop();
}

void SharedJobTimer::addListener(JobTimerListener* listener)
{
    if (listener) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_listeners.insert(listener);
    }
}

void SharedJobTimer::removeListener(JobTimerListener* listener)
{
    if (listener) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_listeners.erase(listener);
    }
}

void SharedJobTimer::onTimeout()
{
    std::vector<JobTimerListener*> snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        snapshot.assign(m_listeners.begin(), m_listeners.end());
    }
    for (JobTimerListener* listener : snapshot) {
        listener->onTimeout();
    }
}

std::shared_ptr<SharedJobTimer> SharedJobTimer::GetSharedFrequencyTimer(unsigned int frequency)
{
    static std::mutex timersMutex;
    static std::unordered_map<unsigned int, std::weak_ptr<SharedJobTimer>> sharedTimers;

    std::lock_guard<std::mutex> lock(timersMutex);
    auto it = sharedTimers.find(frequency);
    if (it != sharedTimers.end()) {
        if (auto existing = it->second.lock()) {
            return existing;
        }
    }
    auto sharedTimer = std::make_shared<SharedJobTimer>(frequency);
    sharedTimers[frequency] = sharedTimer;
    return sharedTimer;
}

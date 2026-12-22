// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "JobTimer.h"

#include <algorithm>
#include <unordered_map>
#include <vector>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/system/error_code.hpp>

namespace {

class TimingRuntime final {
public:
    TimingRuntime()
        : m_work(boost::asio::make_work_guard(m_service))
        , m_thread([this]() { m_service.run(); })
    {
    }

    ~TimingRuntime()
    {
        m_work.reset();
        m_service.stop();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    TimingRuntime(const TimingRuntime&) = delete;
    TimingRuntime& operator=(const TimingRuntime&) = delete;

    boost::asio::io_context& service() noexcept { return m_service; }

private:
    boost::asio::io_context m_service;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> m_work;
    std::thread m_thread;
};

TimingRuntime& timingRuntime()
{
    static TimingRuntime runtime;
    return runtime;
}

} // namespace

struct JobTimer::State : std::enable_shared_from_this<JobTimer::State> {
    std::mutex mutex;
    std::condition_variable cv;
    std::chrono::milliseconds interval;
    JobTimerListener* listener;
    boost::asio::steady_timer timer;
    bool started = false;
    bool stopped = false;
    bool inCallback = false;
    std::thread::id callbackThreadId{};

    State(std::chrono::milliseconds iv, JobTimerListener* l)
        : interval(iv)
        , listener(l)
        , timer(timingRuntime().service())
    {
    }

    void scheduleNextLocked(bool initial)
    {
        const auto now = std::chrono::steady_clock::now();
        auto next = initial ? (now + interval) : (timer.expiry() + interval);
        if (next < now) {
            next = now + interval;
        }
        timer.expires_at(next);
        std::weak_ptr<State> weak = weak_from_this();
        timer.async_wait([weak](const boost::system::error_code& ec) {
            if (auto self = weak.lock()) {
                self->onWaitComplete(ec);
            }
        });
    }

    void onWaitComplete(const boost::system::error_code& ec)
    {
        JobTimerListener* target = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (ec || stopped || !started || !listener) {
                return;
            }
            inCallback = true;
            callbackThreadId = std::this_thread::get_id();
            target = listener;
        }

        target->onTimeout();

        {
            std::lock_guard<std::mutex> lock(mutex);
            inCallback = false;
            callbackThreadId = std::thread::id{};
            if (!stopped && started && listener) {
                scheduleNextLocked(false);
            }
        }
        cv.notify_all();
    }
};

JobTimer::JobTimer(unsigned int frequency, JobTimerListener* listener)
    : m_state(std::make_shared<State>(
          std::chrono::milliseconds(std::max(1u, 1000u / std::max(1u, frequency))),
          listener))
{
}

JobTimer::~JobTimer()
{
    stop();
}

void JobTimer::start()
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->stopped || m_state->started) {
        return;
    }
    m_state->started = true;
    m_state->scheduleNextLocked(true);
}

void JobTimer::stop()
{
    std::unique_lock<std::mutex> lock(m_state->mutex);
    m_state->stopped = true;
    m_state->started = false;
    m_state->listener = nullptr;
    boost::system::error_code ec;
    m_state->timer.cancel(ec);
    const auto selfTid = std::this_thread::get_id();
    m_state->cv.wait(lock, [this, selfTid]() {
        return !m_state->inCallback || m_state->callbackThreadId == selfTid;
    });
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
    if (!listener) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_listeners.insert(listener);
}

void SharedJobTimer::removeListener(JobTimerListener* listener)
{
    if (!listener) {
        return;
    }
    std::unique_lock<std::mutex> lock(m_mutex);
    m_listeners.erase(listener);
    const auto selfTid = std::this_thread::get_id();
    m_cv.wait(lock, [this, selfTid]() {
        return !m_inCallback || m_callbackThreadId == selfTid;
    });
}

void SharedJobTimer::onTimeout()
{
    std::vector<JobTimerListener*> snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_listeners.empty()) {
            return;
        }
        m_inCallback = true;
        m_callbackThreadId = std::this_thread::get_id();
        snapshot.assign(m_listeners.begin(), m_listeners.end());
    }

    for (JobTimerListener* listener : snapshot) {
        listener->onTimeout();
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_inCallback = false;
        m_callbackThreadId = std::thread::id{};
    }
    m_cv.notify_all();
}

std::shared_ptr<SharedJobTimer> SharedJobTimer::GetSharedFrequencyTimer(unsigned int frequency)
{
    static std::mutex timersMutex;
    static std::unordered_map<unsigned int, std::weak_ptr<SharedJobTimer>> sharedTimers;

    std::lock_guard<std::mutex> lock(timersMutex);
    if (auto it = sharedTimers.find(frequency); it != sharedTimers.end()) {
        if (auto existing = it->second.lock()) {
            return existing;
        }
    }
    auto sharedTimer = std::make_shared<SharedJobTimer>(frequency);
    sharedTimers[frequency] = sharedTimer;
    return sharedTimer;
}

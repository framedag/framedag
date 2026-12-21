// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef JobTimer_h
#define JobTimer_h

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <set>

#include <boost/asio/steady_timer.hpp>
#include <boost/system/error_code.hpp>

class JobTimerListener {
public:
    virtual ~JobTimerListener() = default;
    virtual void onTimeout() = 0;
};

class JobTimer {
public:
    JobTimer(unsigned int frequency, JobTimerListener* listener);
    ~JobTimer();

    void start();
    void stop();

private:
    void scheduleNext();
    void onTimeout(const boost::system::error_code& ec);
    void handleJob();

private:
    std::atomic<bool> m_isClosing;
    std::atomic<bool> m_isRunning;

    std::chrono::milliseconds m_interval;
    JobTimerListener* m_listener;

    std::unique_ptr<boost::asio::steady_timer> m_timer;
    std::mutex m_timerMutex;
};

class SharedJobTimer : public JobTimerListener {
public:
    explicit SharedJobTimer(unsigned int frequency);
    ~SharedJobTimer() override;

    static std::shared_ptr<SharedJobTimer> GetSharedFrequencyTimer(unsigned int frequency);
    void addListener(JobTimerListener* listener);
    void removeListener(JobTimerListener* listener);

    void onTimeout() override;

private:
    JobTimer m_jobTimer;
    std::mutex m_mutex;
    std::set<JobTimerListener*> m_listeners;
};

#endif

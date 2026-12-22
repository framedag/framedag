// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef JobTimer_h
#define JobTimer_h

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

class JobTimerListener {
public:
    virtual ~JobTimerListener() = default;
    virtual void onTimeout() = 0;
};

class JobTimer final {
public:
    JobTimer(unsigned int frequency, JobTimerListener* listener);
    ~JobTimer();

    JobTimer(const JobTimer&) = delete;
    JobTimer& operator=(const JobTimer&) = delete;
    JobTimer(JobTimer&&) = delete;
    JobTimer& operator=(JobTimer&&) = delete;

    void start();
    void stop();

private:
    struct State;
    std::shared_ptr<State> m_state;
};

class SharedJobTimer final : public JobTimerListener {
public:
    explicit SharedJobTimer(unsigned int frequency);
    ~SharedJobTimer() override;

    SharedJobTimer(const SharedJobTimer&) = delete;
    SharedJobTimer& operator=(const SharedJobTimer&) = delete;
    SharedJobTimer(SharedJobTimer&&) = delete;
    SharedJobTimer& operator=(SharedJobTimer&&) = delete;

    [[nodiscard]] static std::shared_ptr<SharedJobTimer> GetSharedFrequencyTimer(unsigned int frequency);
    void addListener(JobTimerListener* listener);
    void removeListener(JobTimerListener* listener);

    void onTimeout() override;

private:
    JobTimer m_jobTimer;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_inCallback = false;
    std::thread::id m_callbackThreadId{};
    std::set<JobTimerListener*> m_listeners;
};

#endif

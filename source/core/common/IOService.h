// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef IOService_h
#define IOService_h

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>

#include <logger.h>

namespace owt_base {

// Wrapped io_context executor thread for transport and serialized async tasks.
class IOService final {
public:
    IOService();
    ~IOService();

    IOService(const IOService&) = delete;
    IOService& operator=(const IOService&) = delete;
    IOService(IOService&&) = delete;
    IOService& operator=(IOService&&) = delete;

    // Get in-process counted tasks number.
    [[nodiscard]] int getInProcessCount() const noexcept
    {
        return m_count.load(std::memory_order_relaxed);
    }

    // Returns true if the caller is currently running on this IOService's worker thread.
    [[nodiscard]] bool isCurrentThread() const noexcept;

    // Post counted task asynchronously onto this executor.
    void post(std::function<void()> task);

    // Run inline if already on this executor thread, otherwise post asynchronously.
    void dispatch(std::function<void()> task);

    // Run inline if already on this executor thread, otherwise post and wait until complete.
    void sync(std::function<void()> task);

    // Get raw io_context.
    [[nodiscard]] boost::asio::io_context& service() noexcept { return m_service; }

private:
    std::atomic<int> m_count{0};
    std::atomic<std::thread::id> m_threadId{};
    boost::asio::io_context m_service;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> m_work;
    std::thread m_thread;
};

// Get an IOService from the global service pool.
[[nodiscard]] std::shared_ptr<IOService> getIOService();

} // namespace owt_base

#endif /* IOService_h */

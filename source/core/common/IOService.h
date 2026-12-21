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
#include <boost/asio/post.hpp>

#include <logger.h>

namespace owt_base {

// Wrapped io_context for transport and async task usage.
class IOService {
public:
    IOService();
    virtual ~IOService();

    // Get in-process counted tasks number.
    int getInProcessCount() const { return m_count.load(std::memory_order_relaxed); }
    // Post counted tasks.
    void post(std::function<void()> task);
    // Get raw io_context.
    boost::asio::io_context& service() { return m_service; }

private:
    std::atomic<int> m_count;
    boost::asio::io_context m_service;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> m_work;
    std::thread m_thread;
};

// Get an IOService from the service pool.
std::shared_ptr<IOService> getIOService();

} /* namespace owt_base */

#endif /* IOService_h */

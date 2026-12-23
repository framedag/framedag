// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_COMMON_METRICS_H_
#define FRAMEDAG_COMMON_METRICS_H_

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>


namespace framedag_base {

class MetricsRegistry {
public:
    enum class Type {
        Counter,
        Gauge,
    };

    static MetricsRegistry& instance();

    void incrementCounter(std::string_view name, double delta = 1.0, std::string_view help = "");
    void setGauge(std::string_view name, double value, std::string_view help = "");
    void addGauge(std::string_view name, double delta, std::string_view help = "");
    double getValue(std::string_view name) const;
    void clear();

    std::string renderPrometheus() const;

private:
    struct Entry {
        Type type = Type::Counter;
        std::string help;
        double value = 0.0;
    };

    mutable std::mutex m_mutex;
    std::map<std::string, Entry> m_entries;
};

class MetricsHttpServer {
public:
    MetricsHttpServer(std::string ip,
                      uint16_t port,
                      MetricsRegistry* registry = &MetricsRegistry::instance());
    ~MetricsHttpServer();

    MetricsHttpServer(const MetricsHttpServer&) = delete;
    MetricsHttpServer& operator=(const MetricsHttpServer&) = delete;

    bool start();
    void stop();
    uint16_t listeningPort() const { return m_listeningPort.load(std::memory_order_acquire); }

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::string m_ip;
    uint16_t m_port;
    MetricsRegistry* m_registry;
    std::atomic<bool> m_running{false};
    std::atomic<uint16_t> m_listeningPort{0};
};

} // namespace framedag_base

#endif // FRAMEDAG_COMMON_METRICS_H_

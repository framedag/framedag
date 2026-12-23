// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "Metrics.h"

#include <charconv>
#include <chrono>
#include <future>

#include <crow.h>

namespace owt_base {

namespace {

using namespace std::chrono_literals;

std::string formatDouble(double v)
{
    char buffer[32]{};
    const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), v);
    return ec == std::errc{} ? std::string(buffer, ptr) : std::string("0");
}

} // namespace

MetricsRegistry& MetricsRegistry::instance()
{
    static MetricsRegistry reg;
    return reg;
}

void MetricsRegistry::incrementCounter(std::string_view name,
                                       double delta,
                                       std::string_view help)
{
    std::scoped_lock lock(m_mutex);
    auto& e = m_entries[std::string(name)];
    e.type = Type::Counter;
    if (!help.empty() && e.help.empty()) {
        e.help = help;
    }
    e.value += delta;
}

void MetricsRegistry::setGauge(std::string_view name,
                               double value,
                               std::string_view help)
{
    std::scoped_lock lock(m_mutex);
    auto& e = m_entries[std::string(name)];
    e.type = Type::Gauge;
    if (!help.empty() && e.help.empty()) {
        e.help = help;
    }
    e.value = value;
}

void MetricsRegistry::addGauge(std::string_view name,
                               double delta,
                               std::string_view help)
{
    std::scoped_lock lock(m_mutex);
    auto& e = m_entries[std::string(name)];
    e.type = Type::Gauge;
    if (!help.empty() && e.help.empty()) {
        e.help = help;
    }
    e.value += delta;
}

double MetricsRegistry::getValue(std::string_view name) const
{
    std::scoped_lock lock(m_mutex);
    auto it = m_entries.find(std::string(name));
    return it == m_entries.end() ? 0.0 : it->second.value;
}

void MetricsRegistry::clear()
{
    std::scoped_lock lock(m_mutex);
    m_entries.clear();
}

std::string MetricsRegistry::renderPrometheus() const
{
    std::scoped_lock lock(m_mutex);
    std::string out;
    for (const auto& [name, entry] : m_entries) {
        if (!entry.help.empty()) {
            out += "# HELP " + name + " " + entry.help + "\n";
        }
        out += "# TYPE " + name + " " +
               (entry.type == Type::Counter ? "counter" : "gauge") + "\n";
        out += name + " " + formatDouble(entry.value) + "\n";
    }
    return out;
}

struct MetricsHttpServer::Impl {
    explicit Impl(const std::string& ip, uint16_t port, MetricsRegistry* registry)
        : m_registry(registry)
    {
        auto& app = m_app;
        app.loglevel(crow::LogLevel::Warning)
            .bindaddr(ip)
            .port(port)
            .concurrency(1)
            .signal_clear();

        CROW_ROUTE(app, "/metrics").methods(crow::HTTPMethod::Get)(
            [registry]() {
                crow::response res(200);
                res.set_header("Content-Type", "text/plain; version=0.0.4; charset=utf-8");
                res.body = registry ? registry->renderPrometheus() : std::string{};
                return res;
            });
        CROW_ROUTE(app, "/health").methods(crow::HTTPMethod::Get)(
            []() {
                crow::response res(200);
                res.set_header("Content-Type", "application/json");
                res.body = R"({"status":"ok"})";
                return res;
            });
        CROW_CATCHALL_ROUTE(app)(
            [](const crow::request&, crow::response& res) {
                res.code = 404;
                res.set_header("Content-Type", "text/plain");
                res.body = "not found";
                res.end();
            });
    }

    ~Impl()
    {
        stop();
    }

    bool start()
    {
        m_future = m_app.run_async();
        if (m_app.wait_for_server_start(3s) == std::cv_status::timeout) {
            stop();
            return false;
        }
        return true;
    }

    void stop()
    {
        if (!m_started) {
            return;
        }
        m_started = false;
        m_app.stop();
        if (m_future.valid()) {
            m_future.wait();
        }
    }

    [[nodiscard]] uint16_t port() const noexcept { return m_app.port(); }

private:
    MetricsRegistry* m_registry;
    crow::SimpleApp m_app;
    std::future<void> m_future;
    bool m_started = true;
};

MetricsHttpServer::MetricsHttpServer(std::string ip, uint16_t port, MetricsRegistry* registry)
    : m_ip(std::move(ip))
    , m_port(port)
    , m_registry(registry ? registry : &MetricsRegistry::instance())
{
}

MetricsHttpServer::~MetricsHttpServer()
{
    stop();
}

bool MetricsHttpServer::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return true;
    }
    try {
        m_impl = std::make_unique<Impl>(m_ip, m_port, m_registry);
        if (!m_impl->start()) {
            m_impl.reset();
            m_running.store(false, std::memory_order_release);
            return false;
        }
        m_listeningPort.store(m_impl->port(), std::memory_order_release);
    } catch (const std::exception&) {
        m_impl.reset();
        m_listeningPort.store(0, std::memory_order_release);
        m_running.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

void MetricsHttpServer::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (m_impl) {
        m_impl->stop();
        m_impl.reset();
    }
    m_listeningPort.store(0, std::memory_order_release);
}

} // namespace owt_base

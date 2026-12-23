// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "Metrics.h"

#include <charconv>

#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

namespace owt_base {

namespace {

namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;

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

class MetricsHttpServer::Session : public std::enable_shared_from_this<Session> {
public:
    Session(tcp::socket socket, MetricsRegistry* registry)
        : m_stream(std::move(socket))
        , m_registry(registry)
    {
    }

    void run()
    {
        http::async_read(
            m_stream, m_buffer, m_req,
            [self = shared_from_this()](beast::error_code ec, std::size_t) {
                if (ec) {
                    return;
                }
                auto res = std::make_shared<http::response<http::string_body>>();
                res->version(self->m_req.version());
                res->keep_alive(false);
                if (self->m_req.method() == http::verb::get &&
                    self->m_req.target() == "/metrics") {
                    res->result(http::status::ok);
                    res->set(http::field::content_type,
                             "text/plain; version=0.0.4; charset=utf-8");
                    res->body() = self->m_registry ? self->m_registry->renderPrometheus() : "";
                } else if (self->m_req.method() == http::verb::get &&
                           self->m_req.target() == "/health") {
                    res->result(http::status::ok);
                    res->set(http::field::content_type, "application/json");
                    res->body() = R"({"status":"ok"})";
                } else {
                    res->result(http::status::not_found);
                    res->set(http::field::content_type, "text/plain");
                    res->body() = "not found";
                }
                res->prepare_payload();
                http::async_write(
                    self->m_stream, *res,
                    [self, res](beast::error_code, std::size_t) {
                        beast::error_code sec;
                        self->m_stream.socket().shutdown(tcp::socket::shutdown_send, sec);
                    });
            });
    }

private:
    beast::tcp_stream m_stream;
    beast::flat_buffer m_buffer;
    http::request<http::string_body> m_req;
    MetricsRegistry* m_registry;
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
        const auto addr = boost::asio::ip::make_address(m_ip);
        const tcp::endpoint ep(addr, m_port);
        m_acceptor = std::make_unique<tcp::acceptor>(m_ioc);
        m_acceptor->open(ep.protocol());
        m_acceptor->set_option(boost::asio::socket_base::reuse_address(true));
        m_acceptor->bind(ep);
        m_acceptor->listen(boost::asio::socket_base::max_listen_connections);
        m_listeningPort.store(m_acceptor->local_endpoint().port(), std::memory_order_release);
    } catch (const std::exception&) {
        m_acceptor.reset();
        m_running.store(false, std::memory_order_release);
        return false;
    }
    doAccept();
    m_ioThread = std::jthread([this] { m_ioc.run(); });
    return true;
}

void MetricsHttpServer::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (m_acceptor) {
        boost::system::error_code ec;
        m_acceptor->close(ec);
    }
    m_ioc.stop();
    if (m_ioThread.joinable()) {
        m_ioThread.join();
    }
    m_acceptor.reset();
}

void MetricsHttpServer::doAccept()
{
    if (!m_running.load(std::memory_order_acquire) || !m_acceptor) {
        return;
    }
    m_acceptor->async_accept([this](boost::system::error_code ec, tcp::socket socket) {
        if (!ec) {
            std::make_shared<Session>(std::move(socket), m_registry)->run();
        }
        if (m_running.load(std::memory_order_acquire)) {
            doAccept();
        }
    });
}

} // namespace owt_base

// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include "IceTransport.h"

#include <condition_variable>
#include <cstring>
#include <thread>

namespace framedag_webrtc {

DEFINE_LOGGER(IceTransport, "framedag.IceTransport");

namespace {

struct GFreeDeleter {
    void operator()(gpointer ptr) const noexcept { g_free(ptr); }
};

struct GSListFreeDeleter {
    void operator()(GSList* list) const noexcept
    {
        if (list) {
            g_slist_free(list);
        }
    }
};

struct NiceCandidateDeleter {
    void operator()(NiceCandidate* candidate) const noexcept
    {
        if (candidate) {
            nice_candidate_free(candidate);
        }
    }
};

struct NiceCandidateListDeleter {
    void operator()(GSList* list) const noexcept
    {
        if (list) {
            g_slist_free_full(list, reinterpret_cast<GDestroyNotify>(nice_candidate_free));
        }
    }
};

class NiceMainLoop {
public:
    static NiceMainLoop& instance()
    {
        static NiceMainLoop loop;
        return loop;
    }

    GMainContext* context() const { return m_context; }

    void runSync(std::function<void()> fn)
    {
        if (g_main_context_is_owner(m_context)) {
            fn();
            return;
        }
        struct TaskData {
            std::function<void()> fn;
            std::mutex mtx;
            std::condition_variable cv;
            bool done = false;
        };
        auto data = std::make_shared<TaskData>();
        data->fn = std::move(fn);
        auto* holder = new std::shared_ptr<TaskData>(data);

        GSource* source = g_idle_source_new();
        g_source_set_priority(source, G_PRIORITY_HIGH);
        g_source_set_callback(
            source,
            [](gpointer userData) -> gboolean {
                auto* ptr = static_cast<std::shared_ptr<TaskData>*>(userData);
                auto task = *ptr;
                task->fn();
                {
                    std::scoped_lock lock(task->mtx);
                    task->done = true;
                }
                task->cv.notify_one();
                return G_SOURCE_REMOVE;
            },
            holder,
            [](gpointer userData) {
                delete static_cast<std::shared_ptr<TaskData>*>(userData);
            });
        g_source_attach(source, m_context);
        g_source_unref(source);

        std::unique_lock<std::mutex> lock(data->mtx);
        data->cv.wait(lock, [&]() { return data->done; });
    }

private:
    NiceMainLoop()
        : m_context(g_main_context_new())
        , m_loop(g_main_loop_new(m_context, FALSE))
    {
        std::mutex readyMtx;
        std::condition_variable readyCv;
        bool ready = false;
        m_thread = std::jthread([this, &readyMtx, &readyCv, &ready]() {
            g_main_context_push_thread_default(m_context);
            {
                std::scoped_lock lock(readyMtx);
                ready = true;
            }
            readyCv.notify_one();
            g_main_loop_run(m_loop);
            g_main_context_pop_thread_default(m_context);
        });
        std::unique_lock<std::mutex> lock(readyMtx);
        readyCv.wait(lock, [&]() { return ready; });
    }

    ~NiceMainLoop()
    {
        if (m_loop) {
            g_main_loop_quit(m_loop);
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
        if (m_loop) {
            g_main_loop_unref(m_loop);
        }
        if (m_context) {
            g_main_context_unref(m_context);
        }
    }

    GMainContext* m_context = nullptr;
    GMainLoop* m_loop = nullptr;
    std::jthread m_thread;
};

std::string_view trimTrailingNewlines(std::string_view line) noexcept
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.remove_suffix(1);
    }
    return line;
}

std::string_view stripAttributePrefix(std::string_view sdpLine) noexcept
{
    std::string_view line = trimTrailingNewlines(sdpLine);
    if (line.starts_with("a=")) {
        line.remove_prefix(2);
    }
    return line;
}

std::string ensureAttributePrefix(std::string_view candidateLine)
{
    const std::string_view line = trimTrailingNewlines(candidateLine);
    if (line.starts_with("a=")) {
        return std::string(line);
    }
    std::string out;
    out.reserve(2 + line.size());
    out += "a=";
    out += line;
    return out;
}

IceState mapNiceState(NiceComponentState s)
{
    switch (s) {
        case NICE_COMPONENT_STATE_DISCONNECTED:
            return IceState::Disconnected;
        case NICE_COMPONENT_STATE_GATHERING:
            return IceState::Gathering;
        case NICE_COMPONENT_STATE_CONNECTING:
            return IceState::Connecting;
        case NICE_COMPONENT_STATE_CONNECTED:
            return IceState::Connected;
        case NICE_COMPONENT_STATE_READY:
            return IceState::Ready;
        case NICE_COMPONENT_STATE_FAILED:
        default:
            return IceState::Failed;
    }
}

} // namespace

IceTransport::IceTransport(Config config, Callbacks callbacks)
    : m_config(std::move(config))
    , m_callbacks(std::move(callbacks))
{
}

IceTransport::~IceTransport()
{
    close();
}

bool IceTransport::start()
{
    bool ok = false;
    NiceMainLoop::instance().runSync([this, &ok]() {
        NiceAgent* agentPtr = nullptr;
        guint sid = 0;
        {
            std::scoped_lock lock(m_mutex);
            if (m_agent) {
                ok = true;
                return;
            }
            m_agent = nice_agent_new(NiceMainLoop::instance().context(), NICE_COMPATIBILITY_RFC5245);
            if (!m_agent) {
                ELOG_ERROR("Failed to create NiceAgent");
                return;
            }

            g_object_set(G_OBJECT(m_agent),
                         "controlling-mode", m_config.controlling ? TRUE : FALSE,
                         "upnp", FALSE,
                         "ice-trickle", TRUE,
                         nullptr);

            if (!m_config.stunServer.empty() && m_config.stunPort > 0) {
                g_object_set(G_OBJECT(m_agent),
                             "stun-server", m_config.stunServer.c_str(),
                             "stun-server-port", static_cast<guint>(m_config.stunPort),
                             nullptr);
            }

            if (m_config.includeLoopback) {
                NiceAddress addr;
                nice_address_init(&addr);
                if (nice_address_set_from_string(&addr, "127.0.0.1")) {
                    nice_agent_add_local_address(m_agent, &addr);
                }
            }

            m_streamId = nice_agent_add_stream(m_agent, 1);
            if (m_streamId == 0) {
                ELOG_ERROR("nice_agent_add_stream failed");
                g_object_unref(m_agent);
                m_agent = nullptr;
                return;
            }

            if (m_config.minPort > 0 && m_config.maxPort >= m_config.minPort) {
                nice_agent_set_port_range(
                    m_agent, m_streamId, 1, m_config.minPort, m_config.maxPort);
            }

            if (!m_config.turnServer.empty() && m_config.turnPort > 0) {
                NiceRelayType relayType = NICE_RELAY_TYPE_TURN_UDP;
                if (m_config.turnTransport == "tcp" || m_config.turnTransport == "TCP") {
                    relayType = NICE_RELAY_TYPE_TURN_TCP;
                } else if (m_config.turnTransport == "tls" || m_config.turnTransport == "TLS") {
                    relayType = NICE_RELAY_TYPE_TURN_TLS;
                }
                const gboolean relayOk = nice_agent_set_relay_info(
                    m_agent,
                    m_streamId,
                    1,
                    m_config.turnServer.c_str(),
                    static_cast<guint>(m_config.turnPort),
                    m_config.turnUsername.c_str(),
                    m_config.turnPassword.c_str(),
                    relayType);
                if (!relayOk) {
                    ELOG_WARN("nice_agent_set_relay_info failed for TURN %s:%u (%s)",
                              m_config.turnServer.c_str(),
                              m_config.turnPort,
                              m_config.turnTransport.c_str());
                } else {
                    ELOG_INFO("Configured TURN relay %s:%u (%s)",
                              m_config.turnServer.c_str(),
                              m_config.turnPort,
                              m_config.turnTransport.c_str());
                }
            }

            {
                std::scoped_lock candLock(m_candMutex);
                m_emittedCandidates.clear();
            }

            gchar* rawUfrag = nullptr;
            gchar* rawPwd = nullptr;
            if (nice_agent_get_local_credentials(m_agent, m_streamId, &rawUfrag, &rawPwd)) {
                const std::unique_ptr<gchar, GFreeDeleter> ufrag(rawUfrag);
                const std::unique_ptr<gchar, GFreeDeleter> pwd(rawPwd);
                if (ufrag) {
                    m_localUfrag = ufrag.get();
                }
                if (pwd) {
                    m_localPwd = pwd.get();
                }
            }

            m_alive.store(true, std::memory_order_release);

            g_signal_connect(m_agent, "new-candidate-full",
                             G_CALLBACK(onNewCandidateFull), this);
            g_signal_connect(m_agent, "candidate-gathering-done",
                             G_CALLBACK(onGatheringDone), this);
            g_signal_connect(m_agent, "component-state-changed",
                             G_CALLBACK(onComponentStateChanged), this);

            nice_agent_attach_recv(
                m_agent, m_streamId, 1, NiceMainLoop::instance().context(),
                onRecv, this);

            agentPtr = m_agent;
            sid = m_streamId;
        }

        // Gather outside m_mutex so synchronous new-candidate-full callbacks cannot deadlock.
        if (!nice_agent_gather_candidates(agentPtr, sid)) {
            ELOG_ERROR("nice_agent_gather_candidates failed");
            m_alive.store(false, std::memory_order_release);
            std::scoped_lock lock(m_mutex);
            if (m_agent) {
                nice_agent_attach_recv(m_agent, m_streamId, 1, NiceMainLoop::instance().context(), nullptr, nullptr);
                g_object_unref(m_agent);
                m_agent = nullptr;
                m_streamId = 0;
            }
            return;
        }

        ok = true;
    });
    return ok;
}

void IceTransport::close()
{
    if (!m_alive.exchange(false, std::memory_order_acq_rel)) {
        std::scoped_lock lock(m_mutex);
        if (!m_agent) {
            return;
        }
    }
    NiceMainLoop::instance().runSync([this]() {
        std::scoped_lock lock(m_mutex);
        if (m_agent) {
            if (m_streamId != 0) {
                nice_agent_attach_recv(
                    m_agent, m_streamId, 1, NiceMainLoop::instance().context(), nullptr, nullptr);
                nice_agent_remove_stream(m_agent, m_streamId);
                m_streamId = 0;
            }
            g_signal_handlers_disconnect_by_data(m_agent, this);
            g_object_unref(m_agent);
            m_agent = nullptr;
        }
        m_state.store(IceState::Disconnected, std::memory_order_release);
    });
}

std::string IceTransport::getLocalUfrag() const
{
    std::scoped_lock lock(m_mutex);
    return m_localUfrag;
}

std::string IceTransport::getLocalPwd() const
{
    std::scoped_lock lock(m_mutex);
    return m_localPwd;
}

bool IceTransport::setRemoteCredentials(const std::string& ufrag, const std::string& pwd)
{
    bool ok = false;
    NiceMainLoop::instance().runSync([&]() {
        std::scoped_lock lock(m_mutex);
        if (!m_agent || m_streamId == 0) {
            return;
        }
        ok = nice_agent_set_remote_credentials(
                 m_agent, m_streamId, ufrag.c_str(), pwd.c_str()) == TRUE;
    });
    return ok;
}

bool IceTransport::addRemoteCandidate(std::string_view candidateSdp)
{
    std::string_view trimmed = trimTrailingNewlines(candidateSdp);
    while (!trimmed.empty() && trimmed.back() == ' ') {
        trimmed.remove_suffix(1);
    }
    if (trimmed.empty() || trimmed.find("end-of-candidates") != std::string::npos) {
        bool ok = false;
        NiceMainLoop::instance().runSync([&]() {
            std::scoped_lock lock(m_mutex);
            if (!m_agent || m_streamId == 0) {
                return;
            }
            nice_agent_peer_candidate_gathering_done(m_agent, m_streamId);
            ok = true;
        });
        return ok;
    }
    const std::string sdpLine = ensureAttributePrefix(trimmed);
    bool ok = false;
    NiceMainLoop::instance().runSync([&]() {
        std::scoped_lock lock(m_mutex);
        if (!m_agent || m_streamId == 0) {
            return;
        }
        NiceCandidate* cand =
            nice_agent_parse_remote_candidate_sdp(m_agent, m_streamId, sdpLine.c_str());
        if (!cand) {
            ELOG_WARN("Failed to parse remote candidate: %s", sdpLine.c_str());
            return;
        }
        GSList* list = g_slist_append(nullptr, cand);
        int added = nice_agent_set_remote_candidates(m_agent, m_streamId, 1, list);
        g_slist_free(list);
        nice_candidate_free(cand);
        ok = (added > 0);
    });
    return ok;
}

int IceTransport::sendPacket(std::span<const uint8_t> data)
{
    if (data.empty() || !m_alive.load(std::memory_order_acquire)) {
        return -1;
    }
    NiceAgent* agent = nullptr;
    guint streamId = 0;
    {
        std::scoped_lock lock(m_mutex);
        agent = m_agent;
        streamId = m_streamId;
        if (!agent || streamId == 0) {
            return -1;
        }
        g_object_ref(agent);
    }
    const int sent = nice_agent_send(
        agent, streamId, 1, static_cast<guint>(data.size()),
        reinterpret_cast<const gchar*>(data.data()));
    g_object_unref(agent);
    return sent;
}

void IceTransport::onNewCandidateFull(NiceAgent* agent,
                                      NiceCandidate* candidate,
                                      gpointer userData)
{
    auto* self = static_cast<IceTransport*>(userData);
    if (!self || !agent || !candidate || !self->m_alive.load(std::memory_order_acquire)) {
        return;
    }
    const std::unique_ptr<gchar, GFreeDeleter> sdp(
        nice_agent_generate_local_candidate_sdp(agent, candidate));
    if (sdp) {
        self->emitCandidate(sdp.get());
    }
}

void IceTransport::emitCandidate(std::string_view candidateSdp)
{
    if (!m_alive.load(std::memory_order_acquire)) {
        return;
    }
    const std::string_view stripped = stripAttributePrefix(candidateSdp);
    if (stripped.empty()) {
        return;
    }
    std::string candidate(stripped);
    {
        std::scoped_lock lock(m_candMutex);
        if (!m_emittedCandidates.insert(candidate).second) {
            return;
        }
    }
    if (m_callbacks.onLocalCandidate) {
        m_callbacks.onLocalCandidate(candidate);
    }
}

void IceTransport::onGatheringDone(NiceAgent* agent, guint streamId, gpointer userData)
{
    auto* self = static_cast<IceTransport*>(userData);
    if (!self || !self->m_alive.load(std::memory_order_acquire)) {
        return;
    }
    // Emit any remaining local candidates not yet trickled via new-candidate-full.
    const std::unique_ptr<GSList, NiceCandidateListDeleter> cands(
        nice_agent_get_local_candidates(agent, streamId, 1));
    for (GSList* it = cands.get(); it != nullptr; it = it->next) {
        auto* cand = static_cast<NiceCandidate*>(it->data);
        const std::unique_ptr<gchar, GFreeDeleter> sdp(
            nice_agent_generate_local_candidate_sdp(agent, cand));
        if (sdp) {
            self->emitCandidate(sdp.get());
        }
    }
    self->handleGatheringDone();
}

void IceTransport::handleGatheringDone()
{
    if (m_callbacks.onGatheringDone) {
        m_callbacks.onGatheringDone();
    }
}

void IceTransport::onComponentStateChanged(NiceAgent* /*agent*/,
                                           guint /*streamId*/,
                                           guint /*componentId*/,
                                           NiceComponentState state,
                                           gpointer userData)
{
    auto* self = static_cast<IceTransport*>(userData);
    if (!self || !self->m_alive.load(std::memory_order_acquire)) {
        return;
    }
    self->handleStateChanged(state);
}

void IceTransport::handleStateChanged(NiceComponentState niceState)
{
    IceState st = mapNiceState(niceState);
    m_state.store(st, std::memory_order_release);
    if (m_callbacks.onStateChanged) {
        m_callbacks.onStateChanged(st);
    }
}

void IceTransport::onRecv(NiceAgent* /*agent*/,
                          guint /*streamId*/,
                          guint /*componentId*/,
                          guint len,
                          gchar* buf,
                          gpointer userData)
{
    auto* self = static_cast<IceTransport*>(userData);
    if (!self || !self->m_alive.load(std::memory_order_acquire) || !buf || len == 0) {
        return;
    }
    self->handleRecv(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(len)));
}

void IceTransport::handleRecv(std::span<const uint8_t> data)
{
    if (m_callbacks.onDataReceived) {
        m_callbacks.onDataReceived(data);
    }
}

} // namespace framedag_webrtc

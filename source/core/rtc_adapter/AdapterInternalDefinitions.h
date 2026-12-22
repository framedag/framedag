// Copyright (C) <2020> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef RTC_ADAPTER_ADAPTER_INTERNAL_DEFINITIONS_H_
#define RTC_ADAPTER_ADAPTER_INTERNAL_DEFINITIONS_H_

#include <concepts>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <utility>

#include <api/environment/environment.h>
#include <api/task_queue/task_queue_base.h>
#include <api/task_queue/task_queue_factory.h>
#include <call/call.h>
#include <call/rtp_transport_controller_send_interface.h>
#include <rtc_base/event.h>
#include <rtc_base/random.h>
#include <rtc_base/time_utils.h>

namespace rtc_adapter {

template <std::invocable Fn>
void runSyncOnQueue(webrtc::TaskQueueBase* queue, Fn&& fn)
{
    if (!queue || queue->IsCurrent()) {
        fn();
        return;
    }
    webrtc::Event done;
    queue->PostTask([fn = std::forward<Fn>(fn), &done]() mutable {
        fn();
        done.Set();
    });
    done.Wait(webrtc::Event::kForever);
}

class LocalSsrcGenerator final {
public:
    [[nodiscard]] static LocalSsrcGenerator& instance()
    {
        static LocalSsrcGenerator gen;
        return gen;
    }

    LocalSsrcGenerator(const LocalSsrcGenerator&) = delete;
    LocalSsrcGenerator& operator=(const LocalSsrcGenerator&) = delete;
    LocalSsrcGenerator(LocalSsrcGenerator&&) = delete;
    LocalSsrcGenerator& operator=(LocalSsrcGenerator&&) = delete;

    [[nodiscard]] uint32_t create()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        while (true) {
            const uint32_t ssrc = m_random.Rand(1u, 0xfffffffeu);
            if (m_used.insert(ssrc).second) {
                return ssrc;
            }
        }
    }

    void release(uint32_t ssrc)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_used.erase(ssrc);
    }

private:
    LocalSsrcGenerator() : m_random(webrtc::TimeMicros()) {}
    std::mutex m_mutex;
    webrtc::Random m_random;
    std::unordered_set<uint32_t> m_used;
};

class CallOwner {
public:
    virtual ~CallOwner() = default;
    virtual const webrtc::Environment& env() const = 0;
    virtual std::shared_ptr<webrtc::Call> call() = 0;
    virtual webrtc::TaskQueueBase* taskQueue() = 0;
    virtual std::shared_ptr<webrtc::RtpTransportControllerSendInterface>
        rtpTransportController() = 0;
    virtual uint32_t estimatedBandwidth(uint32_t ssrc) = 0;
    virtual void registerVideoSender(uint32_t ssrc) = 0;
    virtual void deregisterVideoSender(uint32_t ssrc) = 0;
};

} // namespace rtc_adapter

#endif
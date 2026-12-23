// Copyright (C) <2020> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "StaticTaskQueueFactory.h"

#include <atomic>
#include <memory>

#include <api/task_queue/default_task_queue_factory.h>
#include <api/task_queue/task_queue_base.h>
#include <rtc_base/checks.h>
#include <rtc_base/event.h>
#include <rtc_base/logging.h>

namespace rtc_adapter {

// TaskQueueProxy forwards tasks to a shared backing TaskQueueBase without deleting it.
class TaskQueueProxy final : public webrtc::TaskQueueBase {
public:
    explicit TaskQueueProxy(webrtc::TaskQueueBase* backing, absl::string_view name)
        : m_backing(backing)
        , m_name(name)
        , m_alive(std::make_shared<std::atomic<bool>>(true))
    {
        RTC_CHECK(m_backing);
    }

    ~TaskQueueProxy() override = default;

    absl::string_view queue_name() const override { return m_name; }

    void Delete() override
    {
        auto alive = m_alive;
        alive->store(false, std::memory_order_release);
        if (!m_backing->IsCurrent()) {
            webrtc::Event done;
            m_backing->PostTask([&done]() { done.Set(); });
            done.Wait(webrtc::Event::kForever);
        }
        delete this;
    }

protected:
    void PostTaskImpl(absl::AnyInvocable<void() &&> task,
                      const PostTaskTraits& /*traits*/,
                      const webrtc::Location& location) override
    {
        std::weak_ptr<std::atomic<bool>> aliveWeak = m_alive;
        TaskQueueProxy* self = this;
        m_backing->PostTask(
            [task = std::move(task), aliveWeak, self]() mutable {
                auto alive = aliveWeak.lock();
                if (!alive || !alive->load(std::memory_order_acquire)) {
                    return;
                }
                webrtc::TaskQueueBase::CurrentTaskQueueSetter setCurrent(self);
                std::move(task)();
            },
            location);
    }

    void PostDelayedTaskImpl(absl::AnyInvocable<void() &&> task,
                             webrtc::TimeDelta delay,
                             const PostDelayedTaskTraits& traits,
                             const webrtc::Location& location) override
    {
        std::weak_ptr<std::atomic<bool>> aliveWeak = m_alive;
        TaskQueueProxy* self = this;
        auto precision = traits.high_precision
            ? webrtc::TaskQueueBase::DelayPrecision::kHigh
            : webrtc::TaskQueueBase::DelayPrecision::kLow;
        m_backing->PostDelayedTaskWithPrecision(
            precision,
            [task = std::move(task), aliveWeak, self]() mutable {
                auto alive = aliveWeak.lock();
                if (!alive || !alive->load(std::memory_order_acquire)) {
                    return;
                }
                webrtc::TaskQueueBase::CurrentTaskQueueSetter setCurrent(self);
                std::move(task)();
            },
            delay,
            location);
    }

private:
    webrtc::TaskQueueBase* m_backing;
    std::string m_name;
    std::shared_ptr<std::atomic<bool>> m_alive;
};

class StaticTaskQueueFactory final : public webrtc::TaskQueueFactory {
public:
    StaticTaskQueueFactory()
        : m_defaultFactory(webrtc::CreateDefaultTaskQueueFactory())
        , m_workerQueue(m_defaultFactory->CreateTaskQueue(
              "CallTaskQueue", webrtc::TaskQueueFactory::Priority::NORMAL))
        , m_decodingQueue(m_defaultFactory->CreateTaskQueue(
              "DecodingQueue", webrtc::TaskQueueFactory::Priority::HIGH))
        , m_sendCtrlQueue(m_defaultFactory->CreateTaskQueue(
              "rtp_send_controller", webrtc::TaskQueueFactory::Priority::NORMAL))
        , m_pacerQueue(m_defaultFactory->CreateTaskQueue(
              "TaskQueuePacedSender", webrtc::TaskQueueFactory::Priority::NORMAL))
    {
    }

    std::unique_ptr<webrtc::TaskQueueBase, webrtc::TaskQueueDeleter> CreateTaskQueue(
        absl::string_view name,
        webrtc::TaskQueueFactory::Priority priority) const override
    {
        webrtc::TaskQueueBase* backing = m_workerQueue.get();
        if (name == "DecodingQueue") {
            backing = m_decodingQueue.get();
        } else if (name == "rtp_send_controller") {
            backing = m_sendCtrlQueue.get();
        } else if (name == "TaskQueuePacedSender") {
            backing = m_pacerQueue.get();
        } else if (name != "CallTaskQueue") {
            // Route auxiliary queues onto the shared worker queue so all
            // Call/VideoReceiveStream internal tasks execute properly in M161.
            backing = m_workerQueue.get();
        }
        (void)priority;
        auto proxy = std::make_unique<TaskQueueProxy>(backing, name);
        return std::unique_ptr<webrtc::TaskQueueBase, webrtc::TaskQueueDeleter>(proxy.release());
    }

private:
    std::unique_ptr<webrtc::TaskQueueFactory> m_defaultFactory;
    std::unique_ptr<webrtc::TaskQueueBase, webrtc::TaskQueueDeleter> m_workerQueue;
    std::unique_ptr<webrtc::TaskQueueBase, webrtc::TaskQueueDeleter> m_decodingQueue;
    std::unique_ptr<webrtc::TaskQueueBase, webrtc::TaskQueueDeleter> m_sendCtrlQueue;
    std::unique_ptr<webrtc::TaskQueueBase, webrtc::TaskQueueDeleter> m_pacerQueue;
};

std::unique_ptr<webrtc::TaskQueueFactory> createStaticTaskQueueFactory()
{
    return std::make_unique<StaticTaskQueueFactory>();
}

} // namespace rtc_adapter

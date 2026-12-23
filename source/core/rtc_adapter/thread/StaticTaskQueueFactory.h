// Copyright (C) <2020> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef RTC_ADAPTER_THREAD_STATIC_TASK_QUEUE_FACTORY_H_
#define RTC_ADAPTER_THREAD_STATIC_TASK_QUEUE_FACTORY_H_

#include <memory>

#include "api/task_queue/task_queue_factory.h"

namespace rtc_adapter {

[[nodiscard]] std::unique_ptr<webrtc::TaskQueueFactory> createStaticTaskQueueFactory();

} // namespace rtc_adapter

#endif /* RTC_ADAPTER_THREAD_STATIC_TASK_QUEUE_FACTORY_H_ */

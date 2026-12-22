// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>

class EventRegistry {
public:
    virtual ~EventRegistry() = default;
    // Sends a notification to the event handler with FIFO ordering.
    [[nodiscard]] virtual bool notifyAsyncEvent(const std::string& event, const std::string& data) = 0;
    // Sends an urgent notification handled ahead of normal notifications (LIFO).
    [[nodiscard]] virtual bool notifyAsyncEventInEmergency(const std::string& event, const std::string& data) = 0;
};

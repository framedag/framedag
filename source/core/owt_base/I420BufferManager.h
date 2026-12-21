// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef I420BufferManager_h
#define I420BufferManager_h

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "I420Buffer.h"
#include "logger.h"

namespace owt_base {

class I420BufferManager {
    DECLARE_LOGGER();

public:
    explicit I420BufferManager(uint32_t maxFrames);
    ~I420BufferManager() = default;

    std::shared_ptr<I420Buffer> getFreeBuffer(uint32_t width, uint32_t height);
    size_t poolSize() const;

private:
    uint32_t m_maxFrames;
    mutable std::mutex m_mutex;
    std::vector<std::shared_ptr<I420Buffer>> m_pool;
};

} // namespace owt_base

#endif /* I420BufferManager_h */

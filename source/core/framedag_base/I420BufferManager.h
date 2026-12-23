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

namespace framedag_base {

class I420BufferManager final {
    DECLARE_LOGGER();

public:
    explicit I420BufferManager(uint32_t maxFrames);
    ~I420BufferManager() = default;

    I420BufferManager(const I420BufferManager&) = delete;
    I420BufferManager& operator=(const I420BufferManager&) = delete;
    I420BufferManager(I420BufferManager&&) = delete;
    I420BufferManager& operator=(I420BufferManager&&) = delete;

    [[nodiscard]] std::shared_ptr<I420Buffer> getFreeBuffer(uint32_t width, uint32_t height);
    [[nodiscard]] size_t poolSize() const;

private:
    uint32_t m_maxFrames;
    mutable std::mutex m_mutex;
    std::vector<std::shared_ptr<I420Buffer>> m_pool;
};

} // namespace framedag_base

#endif /* I420BufferManager_h */

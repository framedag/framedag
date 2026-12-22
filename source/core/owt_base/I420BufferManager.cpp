// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "I420BufferManager.h"

#include <algorithm>

namespace owt_base {

DEFINE_LOGGER(I420BufferManager, "owt.I420BufferManager");

I420BufferManager::I420BufferManager(uint32_t maxFrames)
    : m_maxFrames(std::max<uint32_t>(1u, maxFrames))
{
}

std::shared_ptr<I420Buffer> I420BufferManager::getFreeBuffer(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0) {
        return nullptr;
    }

    const int w = static_cast<int>(width);
    const int h = static_cast<int>(height);

    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& buf : m_pool) {
        if (buf.use_count() == 1 && buf->width() == w && buf->height() == h) {
            return buf;
        }
    }

    // Reclaim an idle buffer of a different size if the pool is full.
    if (m_pool.size() >= m_maxFrames) {
        for (auto& slot : m_pool) {
            if (slot.use_count() == 1) {
                auto replacement = I420Buffer::Create(w, h);
                if (replacement) {
                    slot = replacement;
                }
                return replacement;
            }
        }
        ELOG_WARN_T("I420BufferManager exhausted (maxFrames=%u)", m_maxFrames);
        return nullptr;
    }

    auto buffer = I420Buffer::Create(w, h);
    if (buffer) {
        m_pool.push_back(buffer);
    }
    return buffer;
}

size_t I420BufferManager::poolSize() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pool.size();
}

} // namespace owt_base

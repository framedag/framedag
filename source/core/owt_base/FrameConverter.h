// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FrameConverter_h
#define FrameConverter_h

#include <memory>

#include <logger.h>

#include "I420Buffer.h"
#include "I420BufferManager.h"

namespace owt_base {

class FrameConverter {
    DECLARE_LOGGER();

public:
    explicit FrameConverter(bool useMsdkVpp = false);
    ~FrameConverter() = default;

    bool convert(const I420Buffer* srcBuffer, I420Buffer* dstI420Buffer);

private:
    std::unique_ptr<I420BufferManager> m_bufferManager;
};

} /* namespace owt_base */

#endif /* FrameConverter_h */

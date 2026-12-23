// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FrameConverter_h
#define FrameConverter_h

#include <logger.h>

#include "I420Buffer.h"

namespace framedag_base {

class FrameConverter final {
    DECLARE_LOGGER();

public:
    explicit FrameConverter(bool useMsdkVpp = false) noexcept { (void)useMsdkVpp; }
    ~FrameConverter() = default;

    FrameConverter(const FrameConverter&) = delete;
    FrameConverter& operator=(const FrameConverter&) = delete;
    FrameConverter(FrameConverter&&) = delete;
    FrameConverter& operator=(FrameConverter&&) = delete;

    [[nodiscard]] bool convert(const I420Buffer* srcBuffer, I420Buffer* dstI420Buffer) const;
};

} // namespace framedag_base

#endif /* FrameConverter_h */

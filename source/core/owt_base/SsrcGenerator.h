// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef SsrcGenerator_h
#define SsrcGenerator_h

#include <cstdint>
#include <mutex>
#include <random>
#include <set>

namespace owt_base {

class SsrcGenerator {
public:
    static SsrcGenerator* GetSsrcGenerator();

    uint32_t CreateSsrc();
    void RegisterSsrc(uint32_t ssrc);
    void ReturnSsrc(uint32_t ssrc);

protected:
    SsrcGenerator();
    ~SsrcGenerator() = default;

private:
    mutable std::mutex m_mutex;
    std::mt19937 m_rng;
    std::set<uint32_t> m_ssrcs;
};

} // namespace owt_base

#endif // SsrcGenerator_h

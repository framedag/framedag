// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#ifndef SsrcGenerator_h
#define SsrcGenerator_h

#include <cstdint>
#include <mutex>
#include <random>
#include <unordered_set>

namespace framedag_base {

class SsrcGenerator final {
public:
    [[nodiscard]] static SsrcGenerator& instance();
    [[nodiscard]] static SsrcGenerator* GetSsrcGenerator() { return &instance(); }

    SsrcGenerator(const SsrcGenerator&) = delete;
    SsrcGenerator& operator=(const SsrcGenerator&) = delete;
    SsrcGenerator(SsrcGenerator&&) = delete;
    SsrcGenerator& operator=(SsrcGenerator&&) = delete;

    [[nodiscard]] uint32_t CreateSsrc();
    void RegisterSsrc(uint32_t ssrc);
    void ReturnSsrc(uint32_t ssrc);

private:
    SsrcGenerator();
    ~SsrcGenerator() = default;

    mutable std::mutex m_mutex;
    std::mt19937 m_rng;
    std::unordered_set<uint32_t> m_ssrcs;
};

} // namespace framedag_base

#endif // SsrcGenerator_h

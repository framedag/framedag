// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "SsrcGenerator.h"

#include <array>

namespace owt_base {

SsrcGenerator& SsrcGenerator::instance()
{
    static SsrcGenerator inst;
    return inst;
}

uint32_t SsrcGenerator::CreateSsrc()
{
    std::uniform_int_distribution<uint32_t> dist(1u, 0xfffffffeu);
    std::lock_guard<std::mutex> lock(m_mutex);
    while (true) {
        const uint32_t ssrc = dist(m_rng);
        if (m_ssrcs.insert(ssrc).second) {
            return ssrc;
        }
    }
}

void SsrcGenerator::RegisterSsrc(uint32_t ssrc)
{
    if (ssrc == 0u || ssrc == 0xffffffffu) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_ssrcs.insert(ssrc);
}

void SsrcGenerator::ReturnSsrc(uint32_t ssrc)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_ssrcs.erase(ssrc);
}

SsrcGenerator::SsrcGenerator()
{
    std::random_device rd;
    std::array<uint32_t, 4> seedData{rd(), rd(), rd(), rd()};
    std::seed_seq seq(seedData.begin(), seedData.end());
    m_rng.seed(seq);
}

} // namespace owt_base

// Copyright (C) <2019> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include "SsrcGenerator.h"

namespace owt_base {

SsrcGenerator* SsrcGenerator::GetSsrcGenerator()
{
    static SsrcGenerator inst;
    return &inst;
}

uint32_t SsrcGenerator::CreateSsrc()
{
    std::uniform_int_distribution<uint32_t> dist(1u, 0xfffffffeu);
    std::lock_guard<std::mutex> lock(m_mutex);
    while (true) {
        uint32_t ssrc = dist(m_rng);
        if (m_ssrcs.insert(ssrc).second) {
            return ssrc;
        }
    }
}

void SsrcGenerator::RegisterSsrc(uint32_t ssrc)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_ssrcs.insert(ssrc);
}

void SsrcGenerator::ReturnSsrc(uint32_t ssrc)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_ssrcs.erase(ssrc);
}

SsrcGenerator::SsrcGenerator()
    : m_rng(std::random_device{}())
{
}

} // namespace owt_base

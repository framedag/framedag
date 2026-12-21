// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "VideoLayoutEngine.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace owt_video {

FitPolicy parseFitPolicy(const std::string& policy)
{
    std::string lower = policy;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (lower == "letterbox") {
        return FitPolicy::Letterbox;
    }
    return FitPolicy::Crop;
}

void VideoLayoutEngine::configure(int maxInput,
                                  FitPolicy fitPolicy,
                                  std::vector<std::vector<RegionSpec>> templates)
{
    m_maxInput = maxInput > 0 ? maxInput : 16;
    m_fitPolicy = fitPolicy;
    m_templates = std::move(templates);
    m_customPinned = false;
    rebuildAutoLayout();
}

void VideoLayoutEngine::reset()
{
    m_streams.clear();
    m_activeRegions.clear();
    m_customPinned = false;
}

std::vector<RegionSpec> VideoLayoutEngine::buildDefaultGrid(size_t count)
{
    std::vector<RegionSpec> regions;
    if (count == 0) {
        return regions;
    }
    if (count == 1) {
        RegionSpec r;
        r.id = "1";
        r.left = {0, 1};
        r.top = {0, 1};
        r.width = {1, 1};
        r.height = {1, 1};
        regions.push_back(r);
        return regions;
    }
    if (count == 2) {
        for (size_t i = 0; i < 2; ++i) {
            RegionSpec r;
            r.id = std::to_string(i + 1);
            r.left = {static_cast<int32_t>(i), 2};
            r.top = {0, 1};
            r.width = {1, 2};
            r.height = {1, 1};
            regions.push_back(r);
        }
        return regions;
    }
    const int32_t cols = static_cast<int32_t>(std::ceil(std::sqrt(static_cast<double>(count))));
    const int32_t rows = static_cast<int32_t>(
        (static_cast<int32_t>(count) + cols - 1) / cols);
    for (int32_t row = 0; row < rows; ++row) {
        for (int32_t col = 0; col < cols; ++col) {
            RegionSpec r;
            r.id = std::to_string(row * cols + col + 1);
            r.left = {col, cols};
            r.top = {row, rows};
            r.width = {1, cols};
            r.height = {1, rows};
            regions.push_back(r);
        }
    }
    return regions;
}

std::vector<RegionSpec> VideoLayoutEngine::pickTemplateForCount(size_t count) const
{
    if (count == 0) {
        return {};
    }
    // Prefer exact match, otherwise smallest template >= count.
    const std::vector<RegionSpec>* best = nullptr;
    for (const auto& tpl : m_templates) {
        if (tpl.size() >= count) {
            if (!best || tpl.size() < best->size()) {
                best = &tpl;
            }
        }
    }
    if (best) {
        return *best;
    }
    return buildDefaultGrid(count);
}

void VideoLayoutEngine::rebuildAutoLayout()
{
    auto oldRegions = m_activeRegions;
    m_activeRegions = pickTemplateForCount(m_streams.size());

    // Preserve previous assignments where possible.
    std::vector<std::string> unassigned = m_streams;
    for (auto& r : m_activeRegions) {
        auto oldIt = std::find_if(oldRegions.begin(), oldRegions.end(),
                                  [&](const RegionSpec& o) { return o.id == r.id; });
        if (oldIt != oldRegions.end() && !oldIt->streamId.empty()) {
            auto uIt = std::find(unassigned.begin(), unassigned.end(), oldIt->streamId);
            if (uIt != unassigned.end()) {
                r.streamId = *uIt;
                unassigned.erase(uIt);
            }
        }
    }
    for (auto& r : m_activeRegions) {
        if (unassigned.empty()) {
            break;
        }
        if (r.streamId.empty()) {
            r.streamId = unassigned.front();
            unassigned.erase(unassigned.begin());
        }
    }
}

bool VideoLayoutEngine::addStream(const std::string& streamId)
{
    if (streamId.empty()) {
        return false;
    }
    if (std::find(m_streams.begin(), m_streams.end(), streamId) != m_streams.end()) {
        return true;
    }
    if (static_cast<int>(m_streams.size()) >= m_maxInput) {
        return false;
    }
    m_streams.push_back(streamId);

    if (m_customPinned) {
        for (auto& r : m_activeRegions) {
            if (r.streamId.empty()) {
                r.streamId = streamId;
                break;
            }
        }
        return true;
    }

    rebuildAutoLayout();
    return true;
}

bool VideoLayoutEngine::removeStream(const std::string& streamId)
{
    auto it = std::find(m_streams.begin(), m_streams.end(), streamId);
    if (it == m_streams.end()) {
        return false;
    }
    m_streams.erase(it);
    for (auto& r : m_activeRegions) {
        if (r.streamId == streamId) {
            r.streamId.clear();
        }
    }
    if (!m_customPinned) {
        rebuildAutoLayout();
    }
    return true;
}

std::optional<std::string> VideoLayoutEngine::getRegion(const std::string& streamId) const
{
    for (const auto& r : m_activeRegions) {
        if (r.streamId == streamId) {
            return r.id;
        }
    }
    return std::nullopt;
}

bool VideoLayoutEngine::setRegion(const std::string& streamId, const std::string& regionId)
{
    if (std::find(m_streams.begin(), m_streams.end(), streamId) == m_streams.end()) {
        return false;
    }
    auto targetIt = std::find_if(m_activeRegions.begin(), m_activeRegions.end(),
                                 [&](const RegionSpec& r) { return r.id == regionId; });
    if (targetIt == m_activeRegions.end()) {
        return false;
    }
    auto srcIt = std::find_if(m_activeRegions.begin(), m_activeRegions.end(),
                              [&](const RegionSpec& r) { return r.streamId == streamId; });
    if (srcIt == targetIt) {
        return true;
    }
    std::string displaced = targetIt->streamId;
    targetIt->streamId = streamId;
    if (srcIt != m_activeRegions.end()) {
        srcIt->streamId = displaced;
    }
    return true;
}

bool VideoLayoutEngine::setPrimary(const std::string& streamId)
{
    if (m_activeRegions.empty()) {
        return false;
    }
    auto primaryIt = std::find_if(m_activeRegions.begin(), m_activeRegions.end(),
                                  [](const RegionSpec& r) { return r.id == "1"; });
    const std::string targetRegionId = (primaryIt != m_activeRegions.end())
                                           ? primaryIt->id
                                           : m_activeRegions.front().id;
    return setRegion(streamId, targetRegionId);
}

std::vector<RegionSpec> VideoLayoutEngine::setLayout(const std::vector<RegionSpec>& customRegions)
{
    if (customRegions.empty()) {
        m_customPinned = false;
        rebuildAutoLayout();
        return m_activeRegions;
    }
    m_activeRegions = customRegions;
    m_customPinned = true;
    return m_activeRegions;
}

RegionSpec VideoLayoutEngine::regionFromProto(const owt::Region& proto)
{
    RegionSpec r;
    r.id = proto.id();
    r.shape = proto.shape().empty() ? "rectangle" : proto.shape();
    if (proto.has_area()) {
        const auto& a = proto.area();
        if (a.has_left()) {
            r.left = {a.left().numerator(), a.left().denominator() ? a.left().denominator() : 1};
        }
        if (a.has_top()) {
            r.top = {a.top().numerator(), a.top().denominator() ? a.top().denominator() : 1};
        }
        if (a.has_width()) {
            r.width = {a.width().numerator(), a.width().denominator() ? a.width().denominator() : 1};
        }
        if (a.has_height()) {
            r.height = {a.height().numerator(), a.height().denominator() ? a.height().denominator() : 1};
        }
    }
    return r;
}

RegionSpec VideoLayoutEngine::regionMapFromProto(const owt::RegionMap& proto)
{
    RegionSpec r = regionFromProto(proto.region());
    if (proto.has_stream()) {
        r.streamId = proto.stream();
    }
    return r;
}

owt::video_agent::VideoLayoutChangeData VideoLayoutEngine::toProto(
    const std::string& owner,
    const std::string& label,
    const std::string& domain) const
{
    owt::video_agent::VideoLayoutChangeData out;
    out.set_owner(owner);
    out.set_label(label);
    if (!domain.empty()) {
        out.set_domain(domain);
    }
    for (const auto& r : m_activeRegions) {
        auto* rm = out.add_regions();
        if (!r.streamId.empty()) {
            rm->set_stream(r.streamId);
        }
        auto* pr = rm->mutable_region();
        pr->set_id(r.id);
        pr->set_shape(r.shape);
        auto* area = pr->mutable_area();
        area->set_left(r.left.toString());
        area->set_top(r.top.toString());
        area->set_width(r.width.toString());
        area->set_height(r.height.toString());
    }
    return out;
}

} // namespace owt_video

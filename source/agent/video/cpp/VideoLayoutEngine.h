// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_VIDEO_LAYOUT_ENGINE_H_
#define OWT_VIDEO_LAYOUT_ENGINE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "video_agent.pb.h"

namespace owt_video {

struct Rational {
    int32_t num = 0;
    int32_t den = 1;

    [[nodiscard]] double toDouble() const noexcept { return den != 0 ? static_cast<double>(num) / static_cast<double>(den) : 0.0; }
    [[nodiscard]] std::string toString() const { return std::to_string(num) + "/" + std::to_string(den); }
};

struct RegionSpec {
    std::string id;
    std::string shape = "rectangle";
    Rational left{0, 1};
    Rational top{0, 1};
    Rational width{1, 1};
    Rational height{1, 1};
    std::string streamId;
};

enum class FitPolicy {
    Crop,
    Letterbox
};

[[nodiscard]] FitPolicy parseFitPolicy(std::string_view policy);

class VideoLayoutEngine {
public:
    VideoLayoutEngine() = default;

    void configure(int maxInput,
                   FitPolicy fitPolicy,
                   std::vector<std::vector<RegionSpec>> templates = {});
    void reset();

    [[nodiscard]] bool addStream(const std::string& streamId);
    [[nodiscard]] bool removeStream(const std::string& streamId);

    [[nodiscard]] std::optional<std::string> getRegion(const std::string& streamId) const;
    [[nodiscard]] bool setRegion(const std::string& streamId, const std::string& regionId);
    [[nodiscard]] bool setPrimary(const std::string& streamId);

    // Pins a custom layout (if empty, reverts to automatic template/grid mode).
    std::vector<RegionSpec> setLayout(const std::vector<RegionSpec>& customRegions);

    [[nodiscard]] const std::vector<RegionSpec>& currentLayout() const noexcept { return m_activeRegions; }
    [[nodiscard]] FitPolicy fitPolicy() const noexcept { return m_fitPolicy; }
    [[nodiscard]] int maxInput() const noexcept { return m_maxInput; }

    owt::video_agent::VideoLayoutChangeData toProto(const std::string& owner,
                                                    const std::string& label,
                                                    const std::string& domain) const;

    static std::vector<RegionSpec> buildDefaultGrid(size_t count);
    static RegionSpec regionFromProto(const owt::Region& proto);
    static RegionSpec regionMapFromProto(const owt::RegionMap& proto);

private:
    void rebuildAutoLayout();
    std::vector<RegionSpec> pickTemplateForCount(size_t count) const;

    int m_maxInput = 16;
    FitPolicy m_fitPolicy = FitPolicy::Crop;
    std::vector<std::vector<RegionSpec>> m_templates;

    std::vector<std::string> m_streams;
    std::vector<RegionSpec> m_activeRegions;
    bool m_customPinned = false;
};

} // namespace owt_video

#endif // OWT_VIDEO_LAYOUT_ENGINE_H_

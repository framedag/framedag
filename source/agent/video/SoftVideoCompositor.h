// Copyright (C) <2019> Intel Corporation
// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0
//
// Derived from Open WebRTC Toolkit (owt-server) SoftVideoCompositor.h;
// modified by FrameDAG for C++20 modernization.

#ifndef FRAMEDAG_SOFT_VIDEO_COMPOSITOR_H_
#define FRAMEDAG_SOFT_VIDEO_COMPOSITOR_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <I420Buffer.h>
#include <MediaFramePipeline.h>
#include <logger.h>

#include "VideoLayoutEngine.h"

namespace framedag_video {

struct RgbColor {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

struct YuvColor {
    uint8_t y = 16;
    uint8_t u = 128;
    uint8_t v = 128;

    static YuvColor fromRgb(RgbColor rgb);
};

class SoftVideoCompositor final : public framedag_base::FrameSource {
    DECLARE_LOGGER();

public:
    SoftVideoCompositor();
    ~SoftVideoCompositor() override;

    SoftVideoCompositor(const SoftVideoCompositor&) = delete;
    SoftVideoCompositor& operator=(const SoftVideoCompositor&) = delete;

    void configure(uint32_t width,
                   uint32_t height,
                   uint32_t fps,
                   RgbColor bgColor,
                   FitPolicy fitPolicy);
    void start();
    void stop();

    void pushInputFrame(const std::string& streamId,
                        std::shared_ptr<framedag_base::I420Buffer> buffer);
    void setInputActive(const std::string& streamId, bool active);
    void removeInput(const std::string& streamId);
    void updateLayout(std::vector<RegionSpec> regions);

    std::shared_ptr<framedag_base::I420Buffer> composeOnce(uint32_t timestamp90k,
                                                      bool deliver = true);

    [[nodiscard]] uint32_t width() const noexcept { return m_width; }
    [[nodiscard]] uint32_t height() const noexcept { return m_height; }
    [[nodiscard]] uint32_t fps() const noexcept { return m_fps; }

private:
    struct InputSlot {
        bool active = true;
        std::shared_ptr<framedag_base::I420Buffer> latestFrame;
    };

    void renderLoop();

    std::atomic<bool> m_running{false};
    std::mutex m_loopMutex;
    std::condition_variable m_loopCv;
    std::jthread m_renderThread;

    mutable std::mutex m_mutex;
    uint32_t m_width = 640;
    uint32_t m_height = 480;
    uint32_t m_fps = 30;
    YuvColor m_bgColor = YuvColor::fromRgb({0, 0, 0});
    FitPolicy m_fitPolicy = FitPolicy::Crop;
    std::vector<RegionSpec> m_layout;
    std::unordered_map<std::string, InputSlot> m_inputs;
    uint32_t m_timestamp90k = 0;
};

} // namespace framedag_video

#endif // FRAMEDAG_SOFT_VIDEO_COMPOSITOR_H_

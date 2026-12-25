// Copyright (C) <2019> Intel Corporation
// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0
//
// Derived from Open WebRTC Toolkit (owt-server) SoftVideoCompositor.cpp;
// modified by FrameDAG for C++20 modernization.

#include "SoftVideoCompositor.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include <libyuv/planar_functions.h>
#include <libyuv/scale.h>

namespace framedag_video {

DEFINE_LOGGER(SoftVideoCompositor, "framedag.SoftVideoCompositor");

namespace {

int alignEven(int v)
{
    return v & ~1;
}

} // namespace

YuvColor YuvColor::fromRgb(RgbColor rgb)
{
    // BT.601 studio-range RGB -> YUV conversion.
    const int r = static_cast<int>(rgb.r);
    const int g = static_cast<int>(rgb.g);
    const int b = static_cast<int>(rgb.b);
    const int y = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
    const int u = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
    const int v = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
    return YuvColor{
        static_cast<uint8_t>(std::clamp(y, 16, 235)),
        static_cast<uint8_t>(std::clamp(u, 16, 240)),
        static_cast<uint8_t>(std::clamp(v, 16, 240))
    };
}

SoftVideoCompositor::SoftVideoCompositor() = default;

SoftVideoCompositor::~SoftVideoCompositor()
{
    stop();
}

void SoftVideoCompositor::configure(uint32_t width,
                                    uint32_t height,
                                    uint32_t fps,
                                    RgbColor bgColor,
                                    FitPolicy fitPolicy)
{
    std::scoped_lock lock(m_mutex);
    m_width = std::max<uint32_t>(2, width & ~1u);
    m_height = std::max<uint32_t>(2, height & ~1u);
    m_fps = std::clamp<uint32_t>(fps, 1, 60);
    m_bgColor = YuvColor::fromRgb(bgColor);
    m_fitPolicy = fitPolicy;
}

void SoftVideoCompositor::start()
{
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    m_renderThread = std::jthread(&SoftVideoCompositor::renderLoop, this);
}

void SoftVideoCompositor::stop()
{
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    m_loopCv.notify_all();
    if (m_renderThread.joinable()) {
        m_renderThread.join();
    }
}

void SoftVideoCompositor::pushInputFrame(const std::string& streamId,
                                         std::shared_ptr<framedag_base::I420Buffer> buffer)
{
    if (streamId.empty() || !buffer) {
        return;
    }
    std::scoped_lock lock(m_mutex);
    auto& slot = m_inputs[streamId];
    if (slot.active) {
        slot.latestFrame = std::move(buffer);
    }
}

void SoftVideoCompositor::setInputActive(const std::string& streamId, bool active)
{
    std::scoped_lock lock(m_mutex);
    auto& slot = m_inputs[streamId];
    slot.active = active;
    if (!active) {
        slot.latestFrame.reset();
    }
}

void SoftVideoCompositor::removeInput(const std::string& streamId)
{
    std::scoped_lock lock(m_mutex);
    m_inputs.erase(streamId);
}

void SoftVideoCompositor::updateLayout(std::vector<RegionSpec> regions)
{
    std::scoped_lock lock(m_mutex);
    m_layout = std::move(regions);
}

std::shared_ptr<framedag_base::I420Buffer> SoftVideoCompositor::composeOnce(uint32_t timestamp90k,
                                                                       bool deliver)
{
    int rootW = 0;
    int rootH = 0;
    YuvColor bg{};
    FitPolicy fit = FitPolicy::Crop;
    struct DrawJob {
        RegionSpec region;
        std::shared_ptr<framedag_base::I420Buffer> frame;
    };
    std::vector<DrawJob> jobs;

    {
        std::scoped_lock lock(m_mutex);
        rootW = static_cast<int>(std::max<uint32_t>(2, m_width & ~1u));
        rootH = static_cast<int>(std::max<uint32_t>(2, m_height & ~1u));
        bg = m_bgColor;
        fit = m_fitPolicy;
        jobs.reserve(m_layout.size());
        for (const auto& r : m_layout) {
            if (r.streamId.empty()) {
                continue;
            }
            auto it = m_inputs.find(r.streamId);
            if (it == m_inputs.end() || !it->second.active || !it->second.latestFrame) {
                continue;
            }
            jobs.push_back(DrawJob{r, it->second.latestFrame});
        }
    }

    auto canvas = framedag_base::I420Buffer::Create(rootW, rootH);
    if (!canvas) {
        return nullptr;
    }

    libyuv::I420Rect(
        canvas->MutableDataY(), canvas->StrideY(),
        canvas->MutableDataU(), canvas->StrideU(),
        canvas->MutableDataV(), canvas->StrideV(),
        0, 0, rootW, rootH,
        bg.y, bg.u, bg.v);

    for (const auto& job : jobs) {
        const auto& r = job.region;
        const auto& src = job.frame;
        if (!src || src->width() < 2 || src->height() < 2) {
            continue;
        }

        int dstX = alignEven(static_cast<int>(std::lround(r.left.toDouble() * rootW)));
        int dstY = alignEven(static_cast<int>(std::lround(r.top.toDouble() * rootH)));
        int dstW = alignEven(static_cast<int>(std::lround(r.width.toDouble() * rootW)));
        int dstH = alignEven(static_cast<int>(std::lround(r.height.toDouble() * rootH)));

        dstX = std::clamp(dstX, 0, rootW);
        dstY = std::clamp(dstY, 0, rootH);
        dstW = std::min(dstW, alignEven(rootW - dstX));
        dstH = std::min(dstH, alignEven(rootH - dstY));
        if (dstW < 2 || dstH < 2) {
            continue;
        }

        int srcX = 0;
        int srcY = 0;
        int srcW = alignEven(src->width());
        int srcH = alignEven(src->height());
        int drawX = dstX;
        int drawY = dstY;
        int drawW = dstW;
        int drawH = dstH;

        const double srcAspect = static_cast<double>(srcW) / static_cast<double>(srcH);
        const double dstAspect = static_cast<double>(dstW) / static_cast<double>(dstH);

        if (fit == FitPolicy::Crop) {
            if (srcAspect > dstAspect) {
                const int croppedW = std::clamp(alignEven(static_cast<int>(std::lround(srcH * dstAspect))), 2, srcW);
                srcX = alignEven((srcW - croppedW) / 2);
                srcW = croppedW;
            } else if (srcAspect < dstAspect) {
                const int croppedH = std::clamp(alignEven(static_cast<int>(std::lround(srcW / dstAspect))), 2, srcH);
                srcY = alignEven((srcH - croppedH) / 2);
                srcH = croppedH;
            }
        } else {
            if (srcAspect > dstAspect) {
                const int fitH = std::clamp(alignEven(static_cast<int>(std::lround(dstW / srcAspect))), 2, dstH);
                drawY = dstY + alignEven((dstH - fitH) / 2);
                drawH = fitH;
            } else if (srcAspect < dstAspect) {
                const int fitW = std::clamp(alignEven(static_cast<int>(std::lround(dstH * srcAspect))), 2, dstW);
                drawX = dstX + alignEven((dstW - fitW) / 2);
                drawW = fitW;
            }
        }

        if (srcW < 2 || srcH < 2 || drawW < 2 || drawH < 2) {
            continue;
        }
        srcX = std::clamp(srcX, 0, src->width() - srcW);
        srcY = std::clamp(srcY, 0, src->height() - srcH);
        drawX = std::clamp(drawX, 0, rootW - drawW);
        drawY = std::clamp(drawY, 0, rootH - drawH);

        libyuv::I420Scale(
            src->DataY() + srcY * src->StrideY() + srcX, src->StrideY(),
            src->DataU() + (srcY / 2) * src->StrideU() + (srcX / 2), src->StrideU(),
            src->DataV() + (srcY / 2) * src->StrideV() + (srcX / 2), src->StrideV(),
            srcW, srcH,
            canvas->MutableDataY() + drawY * canvas->StrideY() + drawX, canvas->StrideY(),
            canvas->MutableDataU() + (drawY / 2) * canvas->StrideU() + (drawX / 2), canvas->StrideU(),
            canvas->MutableDataV() + (drawY / 2) * canvas->StrideV() + (drawX / 2), canvas->StrideV(),
            drawW, drawH,
            libyuv::kFilterBilinear);
    }

    if (deliver) {
        framedag_base::RawVideoFrame raw;
        raw.buffer = canvas;
        raw.timestamp = timestamp90k;

        framedag_base::Frame outFrame{};
        outFrame.format = framedag_base::FRAME_FORMAT_I420;
        outFrame.payload = reinterpret_cast<uint8_t*>(&raw);
        outFrame.length = 0;
        outFrame.timeStamp = timestamp90k;
        outFrame.additionalInfo.video.width = static_cast<uint16_t>(rootW);
        outFrame.additionalInfo.video.height = static_cast<uint16_t>(rootH);
        outFrame.additionalInfo.video.isKeyFrame = true;
        deliverFrame(outFrame);
    }

    return canvas;
}

void SoftVideoCompositor::renderLoop()
{
    while (m_running.load(std::memory_order_acquire)) {
        uint32_t fps = 30;
        {
            std::scoped_lock lock(m_mutex);
            fps = std::max<uint32_t>(1, m_fps);
        }
        const auto interval = std::chrono::microseconds{1'000'000 / fps};
        const auto nextTick = std::chrono::steady_clock::now() + interval;

        const uint32_t ts = m_timestamp90k;
        m_timestamp90k += (90000 / fps);
        composeOnce(ts, true);

        std::unique_lock<std::mutex> lock(m_loopMutex);
        m_loopCv.wait_until(lock, nextTick, [this] {
            return !m_running.load(std::memory_order_acquire);
        });
    }
}

} // namespace framedag_video

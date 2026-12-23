// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

// Native C++20 I420 planar buffer and raw video frame types replacing legacy
// WebRTC M59 webrtc::I420Buffer / webrtc::VideoFrame in framedag_base.

#ifndef I420Buffer_h
#define I420Buffer_h

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

namespace framedag_base {

class I420Buffer final {
public:
    static constexpr int kMaxDimension = 16384;

    struct PrivateCtorTag {
    private:
        PrivateCtorTag() = default;
        friend class I420Buffer;
    };

    [[nodiscard]] static std::shared_ptr<I420Buffer> Create(int width, int height)
    {
        if (width <= 0 || height <= 0 || width > kMaxDimension || height > kMaxDimension) {
            return nullptr;
        }
        return std::make_shared<I420Buffer>(PrivateCtorTag{}, width, height);
    }

    I420Buffer(PrivateCtorTag, int width, int height)
        : m_width(width)
        , m_height(height)
        , m_strideY(alignUp(width, 32))
        , m_strideU(alignUp((width + 1) / 2, 32))
        , m_strideV(alignUp((width + 1) / 2, 32))
    {
        const size_t sizeY = static_cast<size_t>(m_strideY) * static_cast<size_t>(m_height);
        const int chromaH = (m_height + 1) / 2;
        const size_t sizeU = static_cast<size_t>(m_strideU) * static_cast<size_t>(chromaH);
        const size_t sizeV = static_cast<size_t>(m_strideV) * static_cast<size_t>(chromaH);
        m_offsetU = sizeY;
        m_offsetV = sizeY + sizeU;
        m_data.resize(sizeY + sizeU + sizeV, 0);
    }

    [[nodiscard]] int width() const noexcept { return m_width; }
    [[nodiscard]] int height() const noexcept { return m_height; }

    [[nodiscard]] int StrideY() const noexcept { return m_strideY; }
    [[nodiscard]] int StrideU() const noexcept { return m_strideU; }
    [[nodiscard]] int StrideV() const noexcept { return m_strideV; }

    [[nodiscard]] int ChromaWidth() const noexcept { return (m_width + 1) / 2; }
    [[nodiscard]] int ChromaHeight() const noexcept { return (m_height + 1) / 2; }

    [[nodiscard]] const uint8_t* DataY() const noexcept { return m_data.data(); }
    [[nodiscard]] const uint8_t* DataU() const noexcept { return m_data.data() + m_offsetU; }
    [[nodiscard]] const uint8_t* DataV() const noexcept { return m_data.data() + m_offsetV; }

    [[nodiscard]] uint8_t* MutableDataY() noexcept { return m_data.data(); }
    [[nodiscard]] uint8_t* MutableDataU() noexcept { return m_data.data() + m_offsetU; }
    [[nodiscard]] uint8_t* MutableDataV() noexcept { return m_data.data() + m_offsetV; }

    [[nodiscard]] std::span<const uint8_t> PlaneY() const noexcept
    {
        return {DataY(), m_offsetU};
    }
    [[nodiscard]] std::span<const uint8_t> PlaneU() const noexcept
    {
        return {DataU(), m_offsetV - m_offsetU};
    }
    [[nodiscard]] std::span<const uint8_t> PlaneV() const noexcept
    {
        return {DataV(), m_data.size() - m_offsetV};
    }

private:
    static constexpr int alignUp(int value, int alignment) noexcept
    {
        return (value + alignment - 1) & ~(alignment - 1);
    }

    int m_width = 0;
    int m_height = 0;
    int m_strideY;
    int m_strideU;
    int m_strideV;
    size_t m_offsetU = 0;
    size_t m_offsetV = 0;
    std::vector<uint8_t> m_data;
};

struct RawVideoFrame {
    std::shared_ptr<I420Buffer> buffer;
    uint32_t timestamp = 0;

    [[nodiscard]] int width() const noexcept { return buffer ? buffer->width() : 0; }
    [[nodiscard]] int height() const noexcept { return buffer ? buffer->height() : 0; }
};

} // namespace framedag_base

#endif /* I420Buffer_h */

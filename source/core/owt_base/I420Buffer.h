// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

// Native C++20 I420 planar buffer and raw video frame types replacing legacy
// WebRTC M59 webrtc::I420Buffer / webrtc::VideoFrame in owt_base.

#ifndef I420Buffer_h
#define I420Buffer_h

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace owt_base {

class I420Buffer {
public:
    static std::shared_ptr<I420Buffer> Create(int width, int height)
    {
        if (width <= 0 || height <= 0) {
            return nullptr;
        }
        return std::shared_ptr<I420Buffer>(new I420Buffer(width, height));
    }

    int width() const { return m_width; }
    int height() const { return m_height; }

    int StrideY() const { return m_strideY; }
    int StrideU() const { return m_strideU; }
    int StrideV() const { return m_strideV; }

    int ChromaWidth() const { return (m_width + 1) / 2; }
    int ChromaHeight() const { return (m_height + 1) / 2; }

    const uint8_t* DataY() const { return m_data.data(); }
    const uint8_t* DataU() const { return m_data.data() + m_offsetU; }
    const uint8_t* DataV() const { return m_data.data() + m_offsetV; }

    uint8_t* MutableDataY() { return m_data.data(); }
    uint8_t* MutableDataU() { return m_data.data() + m_offsetU; }
    uint8_t* MutableDataV() { return m_data.data() + m_offsetV; }

private:
    static constexpr int alignUp(int value, int alignment)
    {
        return (value + alignment - 1) & ~(alignment - 1);
    }

    I420Buffer(int width, int height)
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

    int m_width;
    int m_height;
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

    int width() const { return buffer ? buffer->width() : 0; }
    int height() const { return buffer ? buffer->height() : 0; }
};

} // namespace owt_base

#endif /* I420Buffer_h */

// Copyright (C) <2020> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

// ABI-stable boundary header between libc++ (libframedag_rtc_adapter.so) and
// libstdc++ (framedag_base / agents / tests). Do NOT put STL containers or smart
// pointers in virtual method signatures or exported symbols.

#ifndef RTC_ADAPTER_RTC_ADAPTER_H_
#define RTC_ADAPTER_RTC_ADAPTER_H_

#include <cstdint>
#include <memory>

#include <MediaFrameDefs.h>

#if defined(FRAMEDAG_RTC_ADAPTER_EXPORTS)
#define FRAMEDAG_RTC_ADAPTER_API __attribute__((visibility("default")))
#else
#define FRAMEDAG_RTC_ADAPTER_API
#endif

namespace rtc_adapter {

class AdapterDataListener {
public:
    virtual ~AdapterDataListener() = default;
    virtual void onAdapterData(char* data, int len) = 0;
};

class AdapterFrameListener {
public:
    virtual ~AdapterFrameListener() = default;
    virtual void onAdapterFrame(const framedag_base::Frame& frame) = 0;
};

class AdapterFeedbackListener {
public:
    virtual ~AdapterFeedbackListener() = default;
    virtual void onFeedback(const framedag_base::FeedbackMsg& msg) = 0;
};

struct AdapterStats {
    int width = 0;
    int height = 0;
    framedag_base::FrameFormat format = framedag_base::FRAME_FORMAT_UNKNOWN;
};

class AdapterStatsListener {
public:
    virtual ~AdapterStatsListener() = default;
    virtual void onAdapterStats(const AdapterStats& stat) = 0;
};

class VideoReceiveAdapter {
public:
    virtual ~VideoReceiveAdapter() = default;
    virtual int onRtpData(char* data, int len) = 0;
    virtual void requestKeyFrame() = 0;
    virtual void setPreferredLayers(int spatialId, int temporalId) = 0;
};

class VideoSendAdapter {
public:
    struct Stats {
        uint32_t total_bitrate_bps = 0;
        uint32_t retransmit_bitrate_bps = 0;
        uint32_t estimated_bandwidth = 0;
    };
    virtual ~VideoSendAdapter() = default;
    virtual void onFrame(const framedag_base::Frame&) = 0;
    virtual int onRtcpData(const char* data, int len) = 0;
    virtual uint32_t ssrc() = 0;
    virtual void reset() = 0;
    virtual Stats getStats() = 0;
};

class AudioReceiveAdapter {
public:
    virtual ~AudioReceiveAdapter() = default;
    virtual int onRtpData(char* data, int len) = 0;
};

class AudioSendAdapter {
public:
    virtual ~AudioSendAdapter() = default;
    virtual void onFrame(const framedag_base::Frame&) = 0;
    virtual int onRtcpData(const char* data, int len) = 0;
    virtual uint32_t ssrc() = 0;
};

class RtcAdapter {
public:
    struct Config {
        uint32_t ssrc = 0;
        int transport_cc = 0;
        int red_payload = 0;
        int ulpfec_payload = 0;
        char mid[32] = {};
        int mid_ext = 0;
        bool bandwidth_estimation = false;
        AdapterDataListener* rtp_listener = nullptr;
        AdapterStatsListener* stats_listener = nullptr;
        AdapterFrameListener* frame_listener = nullptr;
        AdapterFeedbackListener* feedback_listener = nullptr;
    };

    virtual VideoReceiveAdapter* createVideoReceiver(const Config&) = 0;
    virtual void destroyVideoReceiver(VideoReceiveAdapter*) = 0;
    virtual VideoSendAdapter* createVideoSender(const Config&) = 0;
    virtual void destroyVideoSender(VideoSendAdapter*) = 0;

    virtual AudioReceiveAdapter* createAudioReceiver(const Config&) = 0;
    virtual void destroyAudioReceiver(AudioReceiveAdapter*) = 0;
    virtual AudioSendAdapter* createAudioSender(const Config&) = 0;
    virtual void destroyAudioSender(AudioSendAdapter*) = 0;
    virtual ~RtcAdapter() = default;

    // Header-only ABI-safe RAII deleters (live strictly in caller TU).
    struct VideoReceiveDeleter {
        RtcAdapter* adapter = nullptr;
        void operator()(VideoReceiveAdapter* p) const noexcept
        {
            if (adapter && p) {
                adapter->destroyVideoReceiver(p);
            }
        }
    };
    struct VideoSendDeleter {
        RtcAdapter* adapter = nullptr;
        void operator()(VideoSendAdapter* p) const noexcept
        {
            if (adapter && p) {
                adapter->destroyVideoSender(p);
            }
        }
    };
    struct AudioReceiveDeleter {
        RtcAdapter* adapter = nullptr;
        void operator()(AudioReceiveAdapter* p) const noexcept
        {
            if (adapter && p) {
                adapter->destroyAudioReceiver(p);
            }
        }
    };
    struct AudioSendDeleter {
        RtcAdapter* adapter = nullptr;
        void operator()(AudioSendAdapter* p) const noexcept
        {
            if (adapter && p) {
                adapter->destroyAudioSender(p);
            }
        }
    };

    [[nodiscard]] std::unique_ptr<VideoReceiveAdapter, VideoReceiveDeleter>
    makeVideoReceiver(const Config& cfg) noexcept
    {
        return {createVideoReceiver(cfg), VideoReceiveDeleter{this}};
    }

    [[nodiscard]] std::unique_ptr<VideoSendAdapter, VideoSendDeleter>
    makeVideoSender(const Config& cfg) noexcept
    {
        return {createVideoSender(cfg), VideoSendDeleter{this}};
    }

    [[nodiscard]] std::unique_ptr<AudioReceiveAdapter, AudioReceiveDeleter>
    makeAudioReceiver(const Config& cfg) noexcept
    {
        return {createAudioReceiver(cfg), AudioReceiveDeleter{this}};
    }

    [[nodiscard]] std::unique_ptr<AudioSendAdapter, AudioSendDeleter>
    makeAudioSender(const Config& cfg) noexcept
    {
        return {createAudioSender(cfg), AudioSendDeleter{this}};
    }
};

using UniqueVideoReceiveAdapter =
    std::unique_ptr<VideoReceiveAdapter, RtcAdapter::VideoReceiveDeleter>;
using UniqueVideoSendAdapter =
    std::unique_ptr<VideoSendAdapter, RtcAdapter::VideoSendDeleter>;
using UniqueAudioReceiveAdapter =
    std::unique_ptr<AudioReceiveAdapter, RtcAdapter::AudioReceiveDeleter>;
using UniqueAudioSendAdapter =
    std::unique_ptr<AudioSendAdapter, RtcAdapter::AudioSendDeleter>;

class FRAMEDAG_RTC_ADAPTER_API RtcAdapterFactory {
public:
    static RtcAdapter* CreateRtcAdapter();
    static void DestroyRtcAdapter(RtcAdapter*);

    struct Deleter {
        void operator()(RtcAdapter* p) const noexcept
        {
            if (p) {
                DestroyRtcAdapter(p);
            }
        }
    };

    [[nodiscard]] static std::unique_ptr<RtcAdapter, Deleter> CreateUnique() noexcept
    {
        return std::unique_ptr<RtcAdapter, Deleter>(CreateRtcAdapter());
    }
};

using UniqueRtcAdapter = std::unique_ptr<RtcAdapter, RtcAdapterFactory::Deleter>;

} // namespace rtc_adapter

#endif

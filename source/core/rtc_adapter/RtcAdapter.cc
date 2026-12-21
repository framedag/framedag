// Copyright (C) <2020> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include <AdapterInternalDefinitions.h>
#include <AudioSendAdapter.h>
#include <RtcAdapter.h>
#include <VideoReceiveAdapter.h>
#include <VideoSendAdapter.h>

#include <map>
#include <memory>
#include <mutex>

#include <api/environment/environment_factory.h>
#include <api/field_trials.h>
#include <api/task_queue/default_task_queue_factory.h>
#include <call/call_config.h>
#include <call/rtp_transport_config.h>
#include <call/rtp_transport_controller_send.h>
#include <rtc_base/event.h>
#include <rtc_base/logging.h>
#include <system_wrappers/include/clock.h>

namespace rtc_adapter {

namespace {

constexpr int kStartBitrateBps = 800000;

struct SharedRuntime {
    std::unique_ptr<webrtc::TaskQueueBase, webrtc::TaskQueueDeleter> callQueue;
    webrtc::Environment env;

    SharedRuntime()
        : env(buildEnv(callQueue))
    {
    }

private:
    static webrtc::Environment buildEnv(
        std::unique_ptr<webrtc::TaskQueueBase, webrtc::TaskQueueDeleter>& outCallQueue)
    {
        auto fieldTrials = webrtc::FieldTrials::Create(
            "WebRTC-KeyframeInterval/"
            "max_wait_for_keyframe_ms:500,"
            "max_wait_for_frame_ms:1500/");
        auto tqFactory = webrtc::CreateDefaultTaskQueueFactory(fieldTrials.get());
        outCallQueue = tqFactory->CreateTaskQueue(
            "CallTaskQueue", webrtc::TaskQueueFactory::Priority::NORMAL);
        webrtc::EnvironmentFactory factory;
        factory.Set(std::move(fieldTrials));
        factory.Set(std::move(tqFactory));
        return factory.Create();
    }
};

SharedRuntime& getSharedRuntime()
{
    static SharedRuntime runtime;
    return runtime;
}

} // namespace

class RtcAdapterImpl final : public RtcAdapter,
                             public CallOwner,
                             public webrtc::TargetTransferRateObserver,
                             public VideoSendAdapterImpl::SendBitrateObserver {
public:
    RtcAdapterImpl();
    ~RtcAdapterImpl() override;

    // Implement RtcAdapter
    VideoReceiveAdapter* createVideoReceiver(const Config&) override;
    void destoryVideoReceiver(VideoReceiveAdapter*) override;
    VideoSendAdapter* createVideoSender(const Config&) override;
    void destoryVideoSender(VideoSendAdapter*) override;
    AudioReceiveAdapter* createAudioReceiver(const Config&) override;
    void destoryAudioReceiver(AudioReceiveAdapter*) override;
    AudioSendAdapter* createAudioSender(const Config&) override;
    void destoryAudioSender(AudioSendAdapter*) override;

    using CallPtr = std::shared_ptr<webrtc::Call>;
    using ControllerSendPtr = std::shared_ptr<webrtc::RtpTransportControllerSendInterface>;

    // Implement CallOwner
    const webrtc::Environment& env() const override { return m_runtime.env; }
    std::shared_ptr<webrtc::Call> call() override { return m_call; }
    webrtc::TaskQueueBase* taskQueue() override { return m_runtime.callQueue.get(); }
    ControllerSendPtr rtpTransportController() override { return m_transportControllerSend; }
    uint32_t estimatedBandwidth(uint32_t ssrc) override;
    void registerVideoSender(uint32_t ssrc) override;
    void deregisterVideoSender(uint32_t ssrc) override;

    // Implement webrtc::TargetTransferRateObserver
    void OnTargetTransferRate(webrtc::TargetTransferRate) override;

    // Implement VideoSendAdapterImpl::SendBitrateObserver
    void notifyBitrate(uint32_t total_bitrate_bps,
                       uint32_t retransmit_bitrate_bps,
                       bool adjustable,
                       uint32_t ssrc) override;

private:
    void initCall();
    void initRtpTransportController();

    SharedRuntime& m_runtime;
    CallPtr m_call;

    // For sender
    ControllerSendPtr m_transportControllerSend;
    std::mutex m_bitrateMutex;
    std::map<uint32_t, uint32_t> m_sendBitrate;
    std::map<uint32_t, bool> m_adjustBitrate;
    std::map<uint32_t, uint32_t> m_allocBitrate;
    uint32_t m_estimatedBandwidth = 0;
};

RtcAdapterImpl::RtcAdapterImpl()
    : m_runtime(getSharedRuntime())
{
}

RtcAdapterImpl::~RtcAdapterImpl()
{
    if (m_transportControllerSend) {
        webrtc::Event done;
        ControllerSendPtr ctrl = std::move(m_transportControllerSend);
        m_runtime.callQueue->PostTask([ctrl = std::move(ctrl), &done]() mutable {
            ctrl.reset();
            done.Set();
        });
        done.Wait(webrtc::Event::kForever);
    }

    if (m_call) {
        webrtc::Event done;
        CallPtr callPtr = std::move(m_call);
        m_runtime.callQueue->PostTask([callPtr = std::move(callPtr), &done]() mutable {
            callPtr.reset();
            done.Set();
        });
        done.Wait(webrtc::Event::kForever);
    }
}

void RtcAdapterImpl::initCall()
{
    if (m_call) {
        return;
    }
    webrtc::Event done;
    m_runtime.callQueue->PostTask([this, &done]() {
        webrtc::CallConfig callConfig(m_runtime.env, m_runtime.callQueue.get());
        m_call = std::shared_ptr<webrtc::Call>(webrtc::Call::Create(std::move(callConfig)));
        done.Set();
    });
    done.Wait(webrtc::Event::kForever);
}

void RtcAdapterImpl::initRtpTransportController()
{
    if (m_transportControllerSend) {
        return;
    }
    RTC_LOG(LS_INFO) << "Init RtpTransportControllerSend";
    webrtc::Event done;
    m_runtime.callQueue->PostTask([this, &done]() {
        webrtc::BitrateConstraints bitrateConstraints;
        bitrateConstraints.start_bitrate_bps = kStartBitrateBps;

        webrtc::RtpTransportConfig config{
            .env = m_runtime.env,
            .bitrate_config = bitrateConstraints,
            .network_state_predictor_factory = nullptr,
            .network_controller_factory = nullptr,
            .network_thread = m_runtime.callQueue.get(),
        };

        m_transportControllerSend =
            std::make_shared<webrtc::RtpTransportControllerSend>(config);
        m_transportControllerSend->RegisterTargetTransferRateObserver(this);
        done.Set();
    });
    done.Wait(webrtc::Event::kForever);
}

void RtcAdapterImpl::OnTargetTransferRate(webrtc::TargetTransferRate msg)
{
    uint32_t target_bitrate_bps = static_cast<uint32_t>(msg.target_rate.bps());
    RTC_LOG(LS_INFO) << "OnTargetTransferRate(bps): " << target_bitrate_bps;
    std::lock_guard<std::mutex> guard(m_bitrateMutex);
    m_estimatedBandwidth = target_bitrate_bps;
}

void RtcAdapterImpl::registerVideoSender(uint32_t ssrc)
{
    std::lock_guard<std::mutex> guard(m_bitrateMutex);
    m_sendBitrate[ssrc] = 0;
    m_adjustBitrate[ssrc] = false;
    m_allocBitrate[ssrc] = 0;
}

void RtcAdapterImpl::deregisterVideoSender(uint32_t ssrc)
{
    std::lock_guard<std::mutex> guard(m_bitrateMutex);
    m_sendBitrate.erase(ssrc);
    m_adjustBitrate.erase(ssrc);
    m_allocBitrate.erase(ssrc);
}

void RtcAdapterImpl::notifyBitrate(uint32_t total_bitrate_bps,
                                   uint32_t /*retransmit_bitrate_bps*/,
                                   bool adjustable,
                                   uint32_t ssrc)
{
    std::lock_guard<std::mutex> guard(m_bitrateMutex);
    if (m_sendBitrate.count(ssrc) == 0) {
        return;
    }
    m_sendBitrate[ssrc] = total_bitrate_bps;
    m_adjustBitrate[ssrc] = adjustable;

    uint32_t total = 0;
    for (const auto& [k, v] : m_sendBitrate) {
        (void)k;
        total += v;
    }
    if (total >= m_estimatedBandwidth) {
        for (const auto& [k, v] : m_sendBitrate) {
            (void)v;
            m_allocBitrate[k] = m_estimatedBandwidth;
        }
    } else {
        uint32_t remaining = m_estimatedBandwidth;
        uint32_t adjustNum = 0;
        for (const auto& [k, v] : m_sendBitrate) {
            if (!m_adjustBitrate[k]) {
                m_allocBitrate[k] = v;
                remaining = (remaining >= v) ? (remaining - v) : 0;
            } else {
                ++adjustNum;
            }
        }
        if (adjustNum > 0) {
            uint32_t adjustBitrate = remaining / adjustNum;
            for (const auto& [k, v] : m_sendBitrate) {
                (void)v;
                if (m_adjustBitrate[k]) {
                    m_allocBitrate[k] = adjustBitrate;
                }
            }
        }
    }
}

uint32_t RtcAdapterImpl::estimatedBandwidth(uint32_t ssrc)
{
    std::lock_guard<std::mutex> guard(m_bitrateMutex);
    auto it = m_allocBitrate.find(ssrc);
    return it != m_allocBitrate.end() ? it->second : 0;
}

VideoReceiveAdapter* RtcAdapterImpl::createVideoReceiver(const Config& config)
{
    initCall();
    return new VideoReceiveAdapterImpl(this, config);
}

void RtcAdapterImpl::destoryVideoReceiver(VideoReceiveAdapter* video_recv_adapter)
{
    delete video_recv_adapter;
}

VideoSendAdapter* RtcAdapterImpl::createVideoSender(const Config& config)
{
    if (config.bandwidth_estimation) {
        initRtpTransportController();
    }
    return new VideoSendAdapterImpl(this, config, this);
}

void RtcAdapterImpl::destoryVideoSender(VideoSendAdapter* video_send_adapter)
{
    delete video_send_adapter;
}

AudioReceiveAdapter* RtcAdapterImpl::createAudioReceiver(const Config& /*config*/)
{
    return nullptr;
}

void RtcAdapterImpl::destoryAudioReceiver(AudioReceiveAdapter* /*audio_recv_adapter*/) {}

AudioSendAdapter* RtcAdapterImpl::createAudioSender(const Config& config)
{
    return new AudioSendAdapterImpl(this, config);
}

void RtcAdapterImpl::destoryAudioSender(AudioSendAdapter* audio_send_adapter)
{
    delete audio_send_adapter;
}

RtcAdapter* RtcAdapterFactory::CreateRtcAdapter()
{
    return new RtcAdapterImpl();
}

void RtcAdapterFactory::DestroyRtcAdapter(RtcAdapter* adapter)
{
    delete adapter;
}

} // namespace rtc_adapter

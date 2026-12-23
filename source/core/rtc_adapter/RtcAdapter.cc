// Copyright (C) <2020> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

#include <AdapterInternalDefinitions.h>
#include <AudioSendAdapter.h>
#include <RtcAdapter.h>
#include <VideoReceiveAdapter.h>
#include <VideoSendAdapter.h>

#include <memory>
#include <mutex>
#include <unordered_map>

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

    RtcAdapterImpl(const RtcAdapterImpl&) = delete;
    RtcAdapterImpl& operator=(const RtcAdapterImpl&) = delete;

    // Implement RtcAdapter
    VideoReceiveAdapter* createVideoReceiver(const Config&) override;
    void destroyVideoReceiver(VideoReceiveAdapter*) override;
    VideoSendAdapter* createVideoSender(const Config&) override;
    void destroyVideoSender(VideoSendAdapter*) override;
    AudioReceiveAdapter* createAudioReceiver(const Config&) override;
    void destroyAudioReceiver(AudioReceiveAdapter*) override;
    AudioSendAdapter* createAudioSender(const Config&) override;
    void destroyAudioSender(AudioSendAdapter*) override;

    using CallPtr = std::shared_ptr<webrtc::Call>;
    using ControllerSendPtr = std::shared_ptr<webrtc::RtpTransportControllerSendInterface>;

    // Implement CallOwner
    const webrtc::Environment& env() const override { return m_runtime.env; }
    std::shared_ptr<webrtc::Call> call() override
    {
        std::scoped_lock lock(m_stateMutex);
        return m_call;
    }
    webrtc::TaskQueueBase* taskQueue() override { return m_runtime.callQueue.get(); }
    ControllerSendPtr rtpTransportController() override
    {
        std::scoped_lock lock(m_stateMutex);
        return m_transportControllerSend;
    }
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
    std::mutex m_stateMutex;
    std::once_flag m_callOnce;
    std::once_flag m_transportOnce;
    CallPtr m_call;
    ControllerSendPtr m_transportControllerSend;

    std::mutex m_bitrateMutex;
    std::unordered_map<uint32_t, uint32_t> m_sendBitrate;
    std::unordered_map<uint32_t, bool> m_adjustBitrate;
    std::unordered_map<uint32_t, uint32_t> m_allocBitrate;
    uint32_t m_estimatedBandwidth = 0;
};

RtcAdapterImpl::RtcAdapterImpl()
    : m_runtime(getSharedRuntime())
{
}

RtcAdapterImpl::~RtcAdapterImpl()
{
    ControllerSendPtr ctrl;
    CallPtr callPtr;
    {
        std::scoped_lock lock(m_stateMutex);
        ctrl = std::move(m_transportControllerSend);
        callPtr = std::move(m_call);
    }

    if (ctrl) {
        webrtc::Event done;
        m_runtime.callQueue->PostTask([this, ctrl = std::move(ctrl), &done]() mutable {
            ctrl->RegisterTargetTransferRateObserver(nullptr);
            ctrl.reset();
            done.Set();
        });
        done.Wait(webrtc::Event::kForever);
    }

    if (callPtr) {
        webrtc::Event done;
        m_runtime.callQueue->PostTask([callPtr = std::move(callPtr), &done]() mutable {
            callPtr.reset();
            done.Set();
        });
        done.Wait(webrtc::Event::kForever);
    }
}

void RtcAdapterImpl::initCall()
{
    std::call_once(m_callOnce, [this]() {
        webrtc::Event done;
        m_runtime.callQueue->PostTask([this, &done]() {
            webrtc::CallConfig callConfig(m_runtime.env, m_runtime.callQueue.get());
            std::shared_ptr<webrtc::Call> created(webrtc::Call::Create(std::move(callConfig)));
            {
                std::scoped_lock lock(m_stateMutex);
                m_call = std::move(created);
            }
            done.Set();
        });
        done.Wait(webrtc::Event::kForever);
    });
}

void RtcAdapterImpl::initRtpTransportController()
{
    std::call_once(m_transportOnce, [this]() {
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

            auto ctrl = std::make_shared<webrtc::RtpTransportControllerSend>(config);
            ctrl->RegisterTargetTransferRateObserver(this);
            {
                std::scoped_lock lock(m_stateMutex);
                m_transportControllerSend = std::move(ctrl);
            }
            done.Set();
        });
        done.Wait(webrtc::Event::kForever);
    });
}

void RtcAdapterImpl::OnTargetTransferRate(webrtc::TargetTransferRate msg)
{
    const uint32_t target_bitrate_bps = static_cast<uint32_t>(msg.target_rate.bps());
    RTC_LOG(LS_INFO) << "OnTargetTransferRate(bps): " << target_bitrate_bps;
    std::scoped_lock guard(m_bitrateMutex);
    m_estimatedBandwidth = target_bitrate_bps;
}

void RtcAdapterImpl::registerVideoSender(uint32_t ssrc)
{
    std::scoped_lock guard(m_bitrateMutex);
    m_sendBitrate[ssrc] = 0;
    m_adjustBitrate[ssrc] = false;
    m_allocBitrate[ssrc] = 0;
}

void RtcAdapterImpl::deregisterVideoSender(uint32_t ssrc)
{
    std::scoped_lock guard(m_bitrateMutex);
    m_sendBitrate.erase(ssrc);
    m_adjustBitrate.erase(ssrc);
    m_allocBitrate.erase(ssrc);
}

void RtcAdapterImpl::notifyBitrate(uint32_t total_bitrate_bps,
                                   uint32_t /*retransmit_bitrate_bps*/,
                                   bool adjustable,
                                   uint32_t ssrc)
{
    std::scoped_lock guard(m_bitrateMutex);
    const auto sendIt = m_sendBitrate.find(ssrc);
    if (sendIt == m_sendBitrate.end()) {
        return;
    }
    sendIt->second = total_bitrate_bps;
    m_adjustBitrate.insert_or_assign(ssrc, adjustable);

    uint64_t total = 0;
    for (const auto& [key, bitrate] : m_sendBitrate) {
        (void)key;
        total += static_cast<uint64_t>(bitrate);
    }
    if (total >= static_cast<uint64_t>(m_estimatedBandwidth)) {
        for (const auto& [key, bitrate] : m_sendBitrate) {
            (void)bitrate;
            m_allocBitrate.insert_or_assign(key, m_estimatedBandwidth);
        }
    } else {
        uint64_t remaining = static_cast<uint64_t>(m_estimatedBandwidth);
        uint32_t adjustNum = 0;
        for (const auto& [key, bitrate] : m_sendBitrate) {
            const auto adjustIt = m_adjustBitrate.find(key);
            if (adjustIt == m_adjustBitrate.end() || !adjustIt->second) {
                m_allocBitrate.insert_or_assign(key, bitrate);
                remaining = (remaining >= bitrate) ? (remaining - bitrate) : 0;
            } else {
                ++adjustNum;
            }
        }
        if (adjustNum > 0) {
            const uint32_t adjustBitrate = static_cast<uint32_t>(remaining / adjustNum);
            for (const auto& [key, bitrate] : m_sendBitrate) {
                (void)bitrate;
                const auto adjustIt = m_adjustBitrate.find(key);
                if (adjustIt != m_adjustBitrate.end() && adjustIt->second) {
                    m_allocBitrate.insert_or_assign(key, adjustBitrate);
                }
            }
        }
    }
}

uint32_t RtcAdapterImpl::estimatedBandwidth(uint32_t ssrc)
{
    std::scoped_lock guard(m_bitrateMutex);
    auto it = m_allocBitrate.find(ssrc);
    return it != m_allocBitrate.end() ? it->second : 0;
}

VideoReceiveAdapter* RtcAdapterImpl::createVideoReceiver(const Config& config)
{
    initCall();
    return std::make_unique<VideoReceiveAdapterImpl>(this, config).release();
}

void RtcAdapterImpl::destroyVideoReceiver(VideoReceiveAdapter* video_recv_adapter)
{
    std::unique_ptr<VideoReceiveAdapter> owner(video_recv_adapter);
}

VideoSendAdapter* RtcAdapterImpl::createVideoSender(const Config& config)
{
    if (config.bandwidth_estimation) {
        initRtpTransportController();
    }
    return std::make_unique<VideoSendAdapterImpl>(this, config, this).release();
}

void RtcAdapterImpl::destroyVideoSender(VideoSendAdapter* video_send_adapter)
{
    std::unique_ptr<VideoSendAdapter> owner(video_send_adapter);
}

AudioReceiveAdapter* RtcAdapterImpl::createAudioReceiver(const Config& /*config*/)
{
    return nullptr;
}

void RtcAdapterImpl::destroyAudioReceiver(AudioReceiveAdapter* /*audio_recv_adapter*/) {}

AudioSendAdapter* RtcAdapterImpl::createAudioSender(const Config& config)
{
    return std::make_unique<AudioSendAdapterImpl>(this, config).release();
}

void RtcAdapterImpl::destroyAudioSender(AudioSendAdapter* audio_send_adapter)
{
    std::unique_ptr<AudioSendAdapter> owner(audio_send_adapter);
}

RtcAdapter* RtcAdapterFactory::CreateRtcAdapter()
{
    return std::make_unique<RtcAdapterImpl>().release();
}

void RtcAdapterFactory::DestroyRtcAdapter(RtcAdapter* adapter)
{
    std::unique_ptr<RtcAdapter> owner(adapter);
}

} // namespace rtc_adapter

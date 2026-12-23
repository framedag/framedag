# FrameDAG C++20 Modernization TODO

目标：逐个审查并改造仓库内全部 C++ 源文件（`source/` 与 `tests/`，共 181 个文件），统一采用现代 C++ / C++20 最佳实践。

状态图例：`[x]` 已完成审查/改造（含“已符合现代 C++ 规范，无需改动”）。

完成情况：全部 181 个文件已审查/改造；`cmake --build build -j` 构建通过；`ctest --test-dir build --output-on-failure --timeout 90` 通过 28/28。

主要改造方向：
- 接口与边界：`std::span` / `std::string_view` / `std::vector` 替代裸指针+长度，减少 const_cast 与隐式拷贝
- 语言特性：`[[nodiscard]]`、`noexcept`、默认成员初始化、删除不必要的拷贝/移动、`std::chrono_literals`、`std::numbers`
- 算法与容器：`std::ranges`、`std::erase`/`erase_if`、`std::array`、`contains`（map/json）、`starts_with`
- 并发与资源：`std::scoped_lock`、`std::call_once`、`std::jthread`、RAII 包装（OpenSSL/GLib/FFmpeg/文件句柄）
- 解析与日志：`std::from_chars` / `std::to_chars`、移除 `std::endl` 强制刷新


## source/agent

- [x] `source/agent/analytics/cpp/AnalyticsAgentService.cpp`
- [x] `source/agent/analytics/cpp/AnalyticsAgentService.h`
- [x] `source/agent/analytics/cpp/AnalyticsPlugin.h`
- [x] `source/agent/analytics/cpp/BuiltinAnalyzers.cpp`
- [x] `source/agent/analytics/cpp/BuiltinAnalyzers.h`
- [x] `source/agent/analytics/cpp/main.cpp`
- [x] `source/agent/audio/cpp/AudioAgentConfig.cpp`
- [x] `source/agent/audio/cpp/AudioAgentConfig.h`
- [x] `source/agent/audio/cpp/AudioAgentService.cpp`
- [x] `source/agent/audio/cpp/AudioAgentService.h`
- [x] `source/agent/audio/cpp/AudioCodec.cpp`
- [x] `source/agent/audio/cpp/AudioCodec.h`
- [x] `source/agent/audio/cpp/AudioMixerEngine.cpp`
- [x] `source/agent/audio/cpp/AudioMixerEngine.h`
- [x] `source/agent/audio/cpp/main.cpp`
- [x] `source/agent/conference/cpp/CascadeBridge.cpp`
- [x] `source/agent/conference/cpp/CascadeBridge.h`
- [x] `source/agent/conference/cpp/ConferenceAgentConfig.cpp`
- [x] `source/agent/conference/cpp/ConferenceAgentConfig.h`
- [x] `source/agent/conference/cpp/ConferenceAgentService.cpp`
- [x] `source/agent/conference/cpp/ConferenceAgentService.h`
- [x] `source/agent/conference/cpp/MediaAgentBridge.cpp`
- [x] `source/agent/conference/cpp/MediaAgentBridge.h`
- [x] `source/agent/conference/cpp/main.cpp`
- [x] `source/agent/recording/cpp/RecordingAgentService.cpp`
- [x] `source/agent/recording/cpp/RecordingAgentService.h`
- [x] `source/agent/recording/cpp/main.cpp`
- [x] `source/agent/sip/cpp/SipGatewayService.cpp`
- [x] `source/agent/sip/cpp/SipGatewayService.h`
- [x] `source/agent/sip/cpp/SipMessage.cpp`
- [x] `source/agent/sip/cpp/SipMessage.h`
- [x] `source/agent/sip/cpp/SipRtpBridge.cpp`
- [x] `source/agent/sip/cpp/SipRtpBridge.h`
- [x] `source/agent/sip/cpp/main.cpp`
- [x] `source/agent/streaming/cpp/StreamingAgentService.cpp`
- [x] `source/agent/streaming/cpp/StreamingAgentService.h`
- [x] `source/agent/streaming/cpp/StreamingDemuxer.cpp`
- [x] `source/agent/streaming/cpp/StreamingDemuxer.h`
- [x] `source/agent/streaming/cpp/StreamingMuxer.cpp`
- [x] `source/agent/streaming/cpp/StreamingMuxer.h`
- [x] `source/agent/streaming/cpp/main.cpp`
- [x] `source/agent/video/cpp/SoftVideoCompositor.cpp`
- [x] `source/agent/video/cpp/SoftVideoCompositor.h`
- [x] `source/agent/video/cpp/VideoAgentConfig.cpp`
- [x] `source/agent/video/cpp/VideoAgentConfig.h`
- [x] `source/agent/video/cpp/VideoAgentService.cpp`
- [x] `source/agent/video/cpp/VideoAgentService.h`
- [x] `source/agent/video/cpp/VideoLayoutEngine.cpp`
- [x] `source/agent/video/cpp/VideoLayoutEngine.h`
- [x] `source/agent/video/cpp/VideoMixerEngine.cpp`
- [x] `source/agent/video/cpp/VideoMixerEngine.h`
- [x] `source/agent/video/cpp/main.cpp`
- [x] `source/agent/webrtc/cpp/DtlsSrtpTransport.cpp`
- [x] `source/agent/webrtc/cpp/DtlsSrtpTransport.h`
- [x] `source/agent/webrtc/cpp/IceTransport.cpp`
- [x] `source/agent/webrtc/cpp/IceTransport.h`
- [x] `source/agent/webrtc/cpp/SdpEngine.cpp`
- [x] `source/agent/webrtc/cpp/SdpEngine.h`
- [x] `source/agent/webrtc/cpp/WebRtcAgentConfig.cpp`
- [x] `source/agent/webrtc/cpp/WebRtcAgentConfig.h`
- [x] `source/agent/webrtc/cpp/WebRtcAgentService.cpp`
- [x] `source/agent/webrtc/cpp/WebRtcAgentService.h`
- [x] `source/agent/webrtc/cpp/WebRtcTransport.cpp`
- [x] `source/agent/webrtc/cpp/WebRtcTransport.h`
- [x] `source/agent/webrtc/cpp/main.cpp`

## source/cluster_manager

- [x] `source/cluster_manager/cpp/ClusterManagerConfig.cpp`
- [x] `source/cluster_manager/cpp/ClusterManagerConfig.h`
- [x] `source/cluster_manager/cpp/ClusterManagerService.cpp`
- [x] `source/cluster_manager/cpp/ClusterManagerService.h`
- [x] `source/cluster_manager/cpp/ClusterScheduler.cpp`
- [x] `source/cluster_manager/cpp/ClusterScheduler.h`
- [x] `source/cluster_manager/cpp/ClusterWorkerClient.cpp`
- [x] `source/cluster_manager/cpp/ClusterWorkerClient.h`
- [x] `source/cluster_manager/cpp/main.cpp`

## source/core

- [x] `source/core/auth/Crypto.cpp`
- [x] `source/core/auth/Crypto.h`
- [x] `source/core/auth/JwksClient.cpp`
- [x] `source/core/auth/JwksClient.h`
- [x] `source/core/auth/Jwt.cpp`
- [x] `source/core/auth/Jwt.h`
- [x] `source/core/common/CliParse.h`
- [x] `source/core/common/EventRegistry.h`
- [x] `source/core/common/IOService.cpp`
- [x] `source/core/common/IOService.h`
- [x] `source/core/common/JobTimer.cpp`
- [x] `source/core/common/JobTimer.h`
- [x] `source/core/common/Metrics.cpp`
- [x] `source/core/common/Metrics.h`
- [x] `source/core/common/logger.h`
- [x] `source/core/common/rtp/Rtcp.h`
- [x] `source/core/common/rtp/RtpHeader.h`
- [x] `source/core/common/rtp/RtpHeaderExt.h`
- [x] `source/core/common/rtputils.h`
- [x] `source/core/framedag_base/AudioUtilitiesNew.cpp`
- [x] `source/core/framedag_base/AudioUtilitiesNew.h`
- [x] `source/core/framedag_base/FFmpegFrameDecoder.cpp`
- [x] `source/core/framedag_base/FFmpegFrameDecoder.h`
- [x] `source/core/framedag_base/FFmpegFrameEncoder.cpp`
- [x] `source/core/framedag_base/FFmpegFrameEncoder.h`
- [x] `source/core/framedag_base/FFmpegUtils.h`
- [x] `source/core/framedag_base/FrameConverter.cpp`
- [x] `source/core/framedag_base/FrameConverter.h`
- [x] `source/core/framedag_base/I420Buffer.h`
- [x] `source/core/framedag_base/I420BufferManager.cpp`
- [x] `source/core/framedag_base/I420BufferManager.h`
- [x] `source/core/framedag_base/MediaFrameDefs.h`
- [x] `source/core/framedag_base/MediaFrameMulticaster.cpp`
- [x] `source/core/framedag_base/MediaFrameMulticaster.h`
- [x] `source/core/framedag_base/MediaFramePipeline.cpp`
- [x] `source/core/framedag_base/MediaFramePipeline.h`
- [x] `source/core/framedag_base/MediaRecorder.cpp`
- [x] `source/core/framedag_base/MediaRecorder.h`
- [x] `source/core/framedag_base/SsrcGenerator.cc`
- [x] `source/core/framedag_base/SsrcGenerator.h`
- [x] `source/core/framedag_base/internal/InternalClient.cpp`
- [x] `source/core/framedag_base/internal/InternalClient.h`
- [x] `source/core/framedag_base/internal/InternalServer.cpp`
- [x] `source/core/framedag_base/internal/InternalServer.h`
- [x] `source/core/framedag_base/internal/TransportBase.cpp`
- [x] `source/core/framedag_base/internal/TransportBase.h`
- [x] `source/core/framedag_base/internal/TransportClient.cpp`
- [x] `source/core/framedag_base/internal/TransportClient.h`
- [x] `source/core/framedag_base/internal/TransportServer.cpp`
- [x] `source/core/framedag_base/internal/TransportServer.h`
- [x] `source/core/framedag_base/selector/AudioRanker.cpp`
- [x] `source/core/framedag_base/selector/AudioRanker.h`
- [x] `source/core/framedag_base/selector/VideoQualitySwitch.cpp`
- [x] `source/core/framedag_base/selector/VideoQualitySwitch.h`
- [x] `source/core/rtc_adapter/AdapterInternalDefinitions.h`
- [x] `source/core/rtc_adapter/AudioSendAdapter.cc`
- [x] `source/core/rtc_adapter/AudioSendAdapter.h`
- [x] `source/core/rtc_adapter/RtcAdapter.cc`
- [x] `source/core/rtc_adapter/RtcAdapter.h`
- [x] `source/core/rtc_adapter/VideoReceiveAdapter.cc`
- [x] `source/core/rtc_adapter/VideoReceiveAdapter.h`
- [x] `source/core/rtc_adapter/VideoSendAdapter.cc`
- [x] `source/core/rtc_adapter/VideoSendAdapter.h`
- [x] `source/core/rtc_adapter/thread/StaticTaskQueueFactory.cc`
- [x] `source/core/rtc_adapter/thread/StaticTaskQueueFactory.h`

## source/management_api

- [x] `source/management_api/cpp/ManagementApiConfig.cpp`
- [x] `source/management_api/cpp/ManagementApiConfig.h`
- [x] `source/management_api/cpp/ManagementApiServer.cpp`
- [x] `source/management_api/cpp/ManagementApiServer.h`
- [x] `source/management_api/cpp/ManagementStore.cpp`
- [x] `source/management_api/cpp/ManagementStore.h`
- [x] `source/management_api/cpp/main.cpp`

## source/portal

- [x] `source/portal/cpp/PortalConfig.cpp`
- [x] `source/portal/cpp/PortalConfig.h`
- [x] `source/portal/cpp/PortalServer.cpp`
- [x] `source/portal/cpp/PortalServer.h`
- [x] `source/portal/cpp/WhipWhepHandler.cpp`
- [x] `source/portal/cpp/WhipWhepHandler.h`
- [x] `source/portal/cpp/main.cpp`

## tests/control

- [x] `tests/control/test_auth_and_oidc.cpp`
- [x] `tests/control/test_cluster_manager.cpp`
- [x] `tests/control/test_conference_agent.cpp`
- [x] `tests/control/test_management_api.cpp`
- [x] `tests/control/test_p1_reliability.cpp`

## tests/core

- [x] `tests/core/test_media_pipeline.cpp`
- [x] `tests/core/test_p1_media_and_metrics.cpp`
- [x] `tests/core/test_protos.cpp`
- [x] `tests/core/test_rtc_adapter.cpp`
- [x] `tests/core/test_video_codecs.cpp`

## tests/extensions

- [x] `tests/extensions/test_analytics_agent.cpp`
- [x] `tests/extensions/test_cascading.cpp`
- [x] `tests/extensions/test_recording_agent.cpp`
- [x] `tests/extensions/test_sip_gateway.cpp`
- [x] `tests/extensions/test_streaming_and_whip_whep.cpp`

## tests/mcu

- [x] `tests/mcu/test_audio_agent_grpc.cpp`
- [x] `tests/mcu/test_audio_mixer.cpp`
- [x] `tests/mcu/test_video_agent_grpc.cpp`
- [x] `tests/mcu/test_video_compositor.cpp`
- [x] `tests/mcu/test_webrtc_mcu_bridge.cpp`

## tests/portal

- [x] `tests/portal/test_portal_e2e.cpp`
- [x] `tests/portal/test_tls_wss_https.cpp`

## tests/webrtc

- [x] `tests/webrtc/test_dtls_srtp.cpp`
- [x] `tests/webrtc/test_internal_transport.cpp`
- [x] `tests/webrtc/test_sdp_engine.cpp`
- [x] `tests/webrtc/test_webrtc_agent_grpc.cpp`
- [x] `tests/webrtc/test_webrtc_e2e.cpp`
- [x] `tests/webrtc/test_webrtc_p0.cpp`

## 第二轮增量改造记录

在清单全部完成的基础上继续做深度审查，增量改造涉及 64 个文件，重点包括：

- SIP：`SipMessage.*` 重写解析与序列化，移除 `std::istringstream`/`std::ostringstream`，改用 `std::string_view`、`std::from_chars`、`std::to_chars`、`std::ranges` 与 `std::array`；`SipGatewayService`/`SipRtpBridge` 使用 `string_view`、`std::jthread` 与零拷贝分散发送
- 流媒体/FFmpeg：`FFmpegUtils.h` 增加 `AVDictionaryHandle` RAII；`StreamingDemuxer`/`StreamingMuxer`/`MediaRecorder` 使用 `AVPacketPtr`、`AVDictionaryHandle`、`ffmpegErrorString`，补齐失败路径上下文清理
- WebRTC：`DtlsSrtpTransport` 用 RAII 管理 `X509`/`EVP_PKEY`、`std::array` 与十六进制直接编码；`IceTransport` 使用 GLib 资源 RAII、`string_view`、`std::jthread`；`I420Buffer` 通过私有构造标签启用 `std::make_shared`
- 并发：服务/测试中的线程统一迁移为 `std::jthread`，时间间隔改用 `std::chrono_literals`/花括号构造
- 容器/算法：`RtcAdapter` 位图映射改为 `std::unordered_map` 并减少重复查找；多处 `std::find`/`std::transform` 迁移到 `std::ranges`
- 测试：补齐 `CliParse.h` 数值解析、移除 `stringstream`/裸数组、统一 `std::array`/`std::jthread`/chrono literals

验证：`cmake --build build -j` 构建通过，`ctest --test-dir build --output-on-failure --timeout 90` 通过 28/28。

# FrameDAG 纯 C++20 与 WebRTC M161 架构重构蓝图

## 1. 现状审计

当前仓库（`framedag`）存在以下核心技术债务：

| 维度 | 现状 | 问题 |
| --- | --- | --- |
| **WebRTC 版本** | 同时依赖 **M59**（`59-server`）和 **M88**（`88-sdk`）两套定制分支 | 双版本并存、大量私有补丁、缺少现代 C++20/H.265/AV1 支持、存在已知安全漏洞 |
| **WebRTC 传输层** | 依赖 `Licode/erizo` + `node-gyp` 绑定（`source/agent/webrtc/rtcConn`） | 代码陈旧、强耦合 Node.js NAN/V8、难以独立演进 |
| **运行时与语言** | 176 个 `.js` 文件（约 50,633 行）+ 14 个 `node-gyp` C++ Addon + 353 个 `.c/.cc/.cpp/.h`（约 56,960 行） | Node.js / C++ 跨边界调用开销大、部署依赖复杂（nvm / npm / node-gyp / RabbitMQ / MongoDB） |
| **构建系统** | `scripts/build.js` + 22 个 `binding.gyp` + 遗留 `source/core/CMakeLists.txt`（CMake 2.8 / C++11） | 无法使用现代 C++20 特性与统一依赖管理 |
| **内部通信** | 混用 RabbitMQ/AMQP 与 gRPC proto | 运维组件重、延迟较高；仓库已有 17 个 `.proto` 定义未充分利用 |
| **日志与基础库** | `log4cxx` + 大量 `boost::thread` / `boost::scoped_ptr` / `boost::asio::io_service`（后续已移除 Boost，统一为 standalone Asio + Crow + IXWebSocket） | 接口过时，Boost 1.83+ 已移除旧式 API |

---

## 2. 目标纯 C++20 架构

```mermaid
flowchart TB
    Client["Web / Native 客户端 (WebRTC + WebSocket + HTTP REST)"]
    MgmtClient["管理端 (HTTP REST)"]

    subgraph ControlPlane["控制面 (纯 C++20 / libstdc++ / gRPC)"]
        Portal["portal (WebSocket + FrameDAG JSON 信令网关)"]
        MgmtAPI["management_api (HTTP REST + 状态存储)"]
        Cluster["cluster_manager (节点调度与健康检查)"]
        Conf["conference_agent (房间 / 流 / 布局控制器)"]
    end

    subgraph MediaPlane["媒体面 (纯 C++20 / 进程内或独立微服务)"]
        WebRTC["webrtc_agent (ICE/DTLS/SRTP + SDP + gRPC)"]
        Audio["audio_agent (PCM 混音 + libopus/FFmpeg)"]
        Video["video_agent (SoftVideoCompositor + FFmpeg 6 编解码)"]
    end

    subgraph CoreLibs["核心基础库"]
        FrameDAGBase["framedag_base (MediaFramePipeline / FFmpeg 6 / libyuv / Selectors)"]
        FrameDAGCommon["framedag_common (spdlog / io_context / steady_timer / RTP 工具)"]
        FrameDAGProtos["framedag_protos (gRPC + Protobuf C++20)"]
        RtcAdapter["libframedag_rtc_adapter.so (ABI 隔离边界 / Clang + libc++)"]
        WebRTCLib["WebRTC M161 libwebrtc.a (Shiguredo 预编译, 含 H.265)"]
    end

    Client <-->|"WebSocket (JSON)"| Portal
    Client <-->|"ICE/DTLS/SRTP"| WebRTC
    MgmtClient <-->|"HTTP REST"| MgmtAPI

    Portal <-->|"gRPC"| Conf
    Portal <-->|"gRPC"| Cluster
    MgmtAPI <-->|"gRPC"| Conf
    MgmtAPI <-->|"gRPC"| Cluster
    Conf <-->|"gRPC"| WebRTC
    Conf <-->|"gRPC"| Audio
    Conf <-->|"gRPC"| Video
    Conf <-->|"gRPC"| Cluster

    WebRTC -->|"Internal RTP/TCP"| Audio
    WebRTC -->|"Internal RTP/TCP"| Video
    Audio -->|"Internal RTP/TCP"| WebRTC
    Video -->|"Internal RTP/TCP"| WebRTC

    WebRTC --> FrameDAGBase
    Audio --> FrameDAGBase
    Video --> FrameDAGBase
    FrameDAGBase --> FrameDAGCommon
    FrameDAGBase --> RtcAdapter
    RtcAdapter --> WebRTCLib
    ControlPlane --> FrameDAGProtos
    MediaPlane --> FrameDAGProtos
```

### 核心技术栈选型
- **语言与构建**：C++20（`CMAKE_CXX_STANDARD 20`）+ CMake 3.25+ + Ninja，彻底移除 Node.js / `node-gyp` / `nvm`。
- **WebRTC 引擎**：统一升级到 **Shiguredo `webrtc-build` M161**（`m161.8219.0.0`，`ubuntu-24.04_x86_64`，原生支持 H.265 与 C++20）。
- **编解码与图像处理**：全面移除遗留 WebRTC M59 依赖，使用系统 **FFmpeg 6.1**（`libavcodec` / `libavutil` / `libswscale`）+ **libyuv** + **libopus** + 原生 C++20 `I420Buffer`。
- **内部 RPC**：复用现有 `source/protos/*.proto`，使用 **gRPC C++20**（完全移除 RabbitMQ/AMQP）。
- **外部协议**：标准 **WebSocket + HTTP REST**，兼容 FrameDAG JSON 消息负载结构（不强求 Socket.IO 握手协议）。
- **日志与并发**：`spdlog` 替代 `log4cxx`；`std::shared_mutex`、`std::mutex`、`std::thread`、standalone `asio::io_context`、`asio::steady_timer` 替代旧式 Boost 接口。

---

## 3. WebRTC M161 统一升级与 ABI 隔离设计

现代上游 `libwebrtc.a` 使用 Chromium 自带的 **Clang + `libc++`（`std::__Cr::`）+ BoringSSL + Abseil** 编译；而 Ubuntu 24.04 上的系统库（`libgrpc++`、`libprotobuf`、`libavcodec`、`libspdlog`、`libgtest`、`libssl`）均基于 **GCC + `libstdc++` + OpenSSL 3**。若直接静态链接，会出现严重的：
1. `std::__Cr::` 与 `std::__cxx11::` STL ABI 冲突；
2. BoringSSL 与 OpenSSL 3 符号冲突；
3. Abseil / protobuf 版本冲突。

因此采用 **严格的动态库 ABI 隔离边界**：

| 层级 | 编译器与标准库 | 导出/依赖控制 |
| --- | --- | --- |
| **`libframedag_rtc_adapter.so`** | Clang + Chromium 匹配 `libc++`（`std::__Cr::`）+ `lld` | `-fvisibility=hidden -fvisibility-inlines-hidden -Wl,-Bsymbolic -Wl,--exclude-libs,ALL -Wl,--version-script=rtc_adapter.map -nostdlib++` |
| **公共头文件 `MediaFrameDefs.h` & `RtcAdapter.h`** | 双编译器兼容（C++20） | 严格使用 POD / C 兼容结构体与虚接口，**零 STL 容器 / `std::string` / 外部网络框架 / WebRTC 头文件跨边界** |
| **宿主层（`framedag_common` / `framedag_protos` / `framedag_base` / 服务 / 测试）** | GCC 13 + `libstdc++` | 仅通过 `FRAMEDAG_RTC_ADAPTER_API` 调用 `rtc_adapter::*`，与 OpenSSL 3 / gRPC / FFmpeg 6 零冲突 |

---

## 4. 模块保留与剔除矩阵

| 模块 | 决策 | 说明 |
| --- | --- | --- |
| `source/protos` (核心 10 个 `.proto`) | **保留并升级** | `format`, `access_agent`, `process_agent` 保留在 `package framedag;` 并通过 `import public` 传递导出；7 个服务 proto（`cluster_manager`, `conference_agent`, `webrtc_agent`, `audio_agent`, `video_agent`, `node_manager`, `internal`）按服务划分子包（如 `framedag.webrtc_agent`），消除原 Node.js 分root加载时的同名消息冲突 |
| `source/core/common` | **保留并重构** | `spdlog` 日志、`io_context`、`steady_timer`、RTP/RTCP 工具 |
| `source/core/rtc_adapter` | **保留并升级** | 升级至 WebRTC M161，封装为 ABI 隔离动态库 `libframedag_rtc_adapter.so` |
| `source/core/framedag_base` | **保留并重构** | 剥离 M59，引入原生 `I420Buffer`、FFmpeg 6 编解码器、`libyuv` 转换器、现代 C++20 流水线与选择器 |
| `webrtc_agent` | **Phase 2 迁移** | 替换 Licode/erizo 为现代 ICE/DTLS/SRTP + SDP 引擎 + gRPC 服务 |
| `audio_agent` | **Phase 3 迁移** | 原生 PCM 混音 + FFmpeg/`libopus` + gRPC 服务 |
| `video_agent` | **Phase 3 迁移** | `SoftVideoCompositor` + `FFmpegFrameEncoder/Decoder` + gRPC 服务 |
| `cluster_manager` | **Phase 4 迁移** | C++20 gRPC 集群注册、心跳与负载调度 |
| `conference_agent` | **Phase 4 迁移** | C++20 gRPC 房间、流、订阅、布局状态机 |
| `management_api` | **Phase 4 迁移** | C++20 HTTP REST API + SQLite/MongoDB 适配 |
| `portal` | **Phase 5 迁移** | C++20 WebSocket + FrameDAG JSON 信令网关 |
| `recording`, `streaming`, `cascading` | **纯 C++20 轻量化重建** | 已落地为 `framedag_recording_agent`、`framedag_streaming_agent` (+ WHIP/WHEP) 与 `CascadeBridge` |
| `analytics`, `sip` | **解耦为外部微服务** | 已落地为独立插件式 `framedag_analytics_agent` 与无 `libre` 的 `framedag_sip_gateway` |
| `sip_portal`, `quic`, `stream_service`, `management_console` | **剔除** | 边缘/历史模块不纳入纯 C++20 范围 |

---

## 5. 五阶段实施路线图

- **Phase 1（当前已落地）**：
  - 建立 CMake 3.25+ / Ninja / C++20 工程骨架与 `scripts/fetch_webrtc.sh`（自动拉取 Shiguredo WebRTC M161 与匹配 `libc++` / Clang）。
  - 编译核心 10 个 `.proto` 为 `framedag_protos`（gRPC C++20）。
  - 现代化 `framedag_common`（`spdlog`、`io_context`、`steady_timer`）。
  - 将 `rtc_adapter` 升级到 WebRTC M161，构建 ABI 隔离的 `libframedag_rtc_adapter.so`（通过 `nm -D` 验证仅导出 `rtc_adapter::*`）。
  - 剥离 M59，现代化 `framedag_base`（`MediaFrameDefs.h`、原生 `I420Buffer`/`I420BufferManager`、`FrameConverter`、`FFmpegFrameDecoder`、新增 `FFmpegFrameEncoder`、`SsrcGenerator`、`AudioRanker`、`VideoQualitySwitch`）。
  - 通过 GoogleTest 验证流水线、FFmpeg 6 编解码闭环、跨 ABI 边界的 WebRTC M161 真实 RTP 收发帧重组与 Protobuf/gRPC。
- **Phase 2（WebRTC 接入层 — 当前已落地）**：
  - 现代化 `source/core/framedag_base/internal/`（`TransportBase`, `TransportServer`, `TransportClient`, `InternalServer`, `InternalClient`）至纯 C++20 `io_context`/TLS/TCP。
  - 在 `source/agent/webrtc/cpp/` 实现去 Licode/Node.js 的纯 C++20 栈：`DtlsSrtpTransport`（OpenSSL 3 DTLS 1.2 + ECDSA P-256 指纹校验 + `libsrtp2`）、`IceTransport`（`libnice` + 共享 GLib `GMainLoop`）、`SdpEngine`（Unified Plan 解析/协商/序列化）、`WebRtcTransport`（动态 PT 映射 + WebRTC M161 `rtc_adapter` 媒体桥接）。
  - 实现 `WebRtcAgentService`（全部 12 个 `framedag.webrtc_agent.WebRTCAgent` gRPC 接口与流式通知）、`WebRtcAgentConfig`（`toml++`）与独立可执行文件 `framedag_webrtc_agent`。
  - 通过 `tests/webrtc/` 5 个测试套验证 SDP、DTLS-SRTP、Internal TCP、真实 UDP/ICE/DTLS/SRTP/VP8/Opus 端到端回环与 gRPC 全生命周期。
- **Phase 3（MCU 媒体处理 — 当前已落地）**：
  - 在 `source/agent/audio/cpp/` 实现纯 C++20 `audio_agent`：`AudioCodec`（`libopus` + G.711 PCMU/PCMA + PCM + FFmpeg 6 `AVChannelLayout`/`swr_alloc_set_opts2` 回退）、`AudioMixerEngine`（20ms 混音线程、基于 `ownerId` 的回声消除 mix-minus、VAD 能量检测）、`AudioAgentConfig`（`toml++`）、`AudioAgentService`（全部 17 个 `framedag.audio_agent.AudioAgent` gRPC 接口与 `onAudioActiveness` 流式通知）及独立可执行文件 `framedag_audio_agent`。
  - 在 `source/agent/video/cpp/` 实现纯 C++20 `video_agent`：`VideoLayoutEngine`（动态网格、模板、区域切换与 `setPrimary`）、`SoftVideoCompositor`（纯 C++20 + `I420Buffer` + `libyuv::I420Scale`，零 WebRTC/Boost 依赖，支持 Crop/Letterbox 与偶数对齐）、`VideoMixerEngine`（FFmpeg 6 解码/合屏/编码、`OutputFeedbackProxy` 关键帧与码率反馈透传）、`VideoAgentConfig`、`VideoAgentService`（全部 20 个 `framedag.video_agent.VideoAgent` gRPC 接口与 `onVideoLayoutChange` 流式通知）及独立可执行文件 `framedag_video_agent`。
  - 通过 `tests/mcu/` 5 个测试套验证 Opus/G.711 编解码、mix-minus 与 VAD、视频合屏色块与 VP8 闭环、Audio/Video gRPC 生命周期及三代理（Audio + Video + WebRTC）跨进程内部 TCP 媒体转发（全部 14/14 测试通过）。
- **Phase 4（控制面服务 — 当前已落地）**：
  - 在 `source/cluster_manager/cpp/` 实现纯 C++20 `cluster_manager`：全部 13 个 `framedag.cluster_manager.ClusterManager` gRPC 接口、6 种调度策略（`least-used`/`most-used`/`last-used`/`round-robin`/`randomly-pick`/`weight-robin`）、区域/ISP/视频编解码能力匹配、任务预留与可中断心跳超时驱逐，以及独立可执行文件 `framedag_cluster_manager`。
  - 在 `source/agent/conference/cpp/` 实现纯 C++20 `conference_agent`：房间/参与者/流/订阅/混流视图状态机、OAM gRPC 接口、基于 `MediaAgentBridge` 的 `ClusterManager`/`WebRtcAgent`/`AudioAgent`/`VideoAgent` 实时编排与 `onTransportProgress`/SDP/布局/VAD 通知中继，以及独立可执行文件 `framedag_conference_agent`。
  - 在 `source/management_api/cpp/` 实现纯 C++20 `management_api`：Crow HTTP/1.1 REST（支持 keep-alive 与 chunked request）服务、OpenSSL 3 HMAC-SHA256 `MAuth` 认证、SQLite 3 持久化（services/rooms/一次性签名 token）、通过 gRPC 代理至 `ConferenceAgent` 的房间实时 OAM 接口，以及独立可执行文件 `framedag_management_api`。
  - 通过 `tests/control/` 3 个测试套验证集群调度与心跳驱逐、五服务（ClusterManager + WebRTC + Audio + Video + Conference）全链路编排、MAuth/SQLite 与 HTTP REST → gRPC OAM 代理（全部 17/17 测试通过）。
- **Phase 5（信令网关、打包与清理 — 当前已落地）**：
  - 在 `source/portal/cpp/` 实现纯 C++20 `portal`：Crow RFC 6455 WebSocket 服务 + IXWebSocket 客户端协议验证、同端口 HTTP `GET /health`、通过 `ManagementApiServer` 校验一次性签名 Token（支持离线 HMAC 回退）、`ClusterManager` 调度与注册、完整 FrameDAG JSON 信令事件（`login`/`logout`/`refreshReconnectionTicket`/`text`/`publish`/`unpublish`/`subscribe`/`unsubscribe`/`soac`/`stream-control`/`subscription-control`）及 `ConferenceAgent` 通知推送，产出独立二进制 `framedag_portal`（默认 `8080`）。
  - 在 `tests/portal/test_portal_e2e.cpp` 完成七服务（ClusterManager + WebRtcAgent + AudioAgent + VideoAgent + ConferenceAgent + ManagementApi + Portal）全链路端到端集成测试（HTTP MAuth 建房/签发 Token → Token 防重放 → WebSocket 登录/聊天/发布/真实 SDP Answer 中继/订阅 SFU 与 MCU 混流/流控/登出）。
  - 提供多阶段 `docker/Dockerfile`、`scripts/start_framedag.sh`、`deploy/systemd/framedag.service` 与更新后的 `README.md`。
  - 彻底清理全部遗留 Node.js（`.js`、`package.json`、`binding*.gyp`）、被剔除边缘模块（`sip`/`quic`/`recording`/`streaming`/`analytics` 等）与 M59/MSDK/VCM/Licode/补丁文件，仓库内 `.js`/`binding*.gyp`/`package.json` 数量清零。
  - 清理 `build/` 后从零全量构建，18/18 CTest 测试通过，7 个独立二进制与 `libframedag_rtc_adapter.so` ABI 隔离边界全部验证通过。

---

## 6. P0 生产加固（当前已落地）

- **真实 Trickle ICE 与 TURN 中继（`source/agent/webrtc/cpp/`）**：
  - `IceTransport` 接入 `libnice` `new-candidate-full` 信号实现候选即时 trickle，并通过 `m_emittedCandidates` 去重；支持空候选/`end-of-candidates` 调用 `nice_agent_peer_candidate_gathering_done`。
  - 支持 `nice_agent_set_relay_info`（`udp`/`tcp`/`tls`），并在 `WebRtcAgentConfig`（TOML）、`framedag_webrtc_agent` CLI（`--stun-*`/`--turn-*`）、`WebRtcAgentService` 与 `WebRtcTransport` 全链路透传。
- **浏览器互通、Simulcast、RTCP 反馈与 H.265/AV1**：
  - `SdpEngine` 支持 `a=rid:`、`a=simulcast:`（`send`↔`recv`）、`sdes:rtp-stream-id`、`abs-send-time`、`goog-remb`、`nack`/`nack pli`/`ccm fir`/`transport-cc`，以及 `preferredCodecs`（含 `H265` PT `121`、`AV1` PT `35`）。
  - `WebRtcTransport` 修复 `remoteSsrc == 0` 跳过入站轨道问题，支持基于 PT 的动态 SSRC 绑定与多 SSRC Simulcast 层映射（RFC 8285 1/2 字节 RID 扩展解析、`setPreferredSimulcastRid`、`setPreferredSvcLayers`）；修复 `createOffer`/`processSignalingOffer` 协商 PT 匹配；`InboundVideoTrack::onFeedback` 在 `REQUEST_KEY_FRAME` 时立即发送 12 字节 RFC 4585 RTCP PLI。
  - `FFmpegFrameEncoder` 配置 `libx265` `repeat-headers=1:log-level=error` 及 `libaom-av1` `usage=realtime`/`cpu-used=8`/`lag-in-frames=0`/`error-resilient=1`，实现 FFmpeg 6 ↔ WebRTC M161 的 H.265 与 AV1 端到端闭环。
- **Internal TCP TLS、HTTPS/CORS/Demo 托管与 WSS**：
  - 修复 `TransportBase.cpp` 中 `TransportSession` SSL 构造函数对已移动 `service` 的解引用缺陷；`TransportServer`/`TransportClient`/`InternalServer`/`InternalClient` 补齐 OpenSSL 3 TLS 握手重载。
  - `ManagementApiServer` 链接 `OpenSSL::SSL`，支持 HTTPS（`--tls-cert`/`--tls-key`）、全响应 CORS 头与 `OPTIONS` `204` 预检，以及 `--demo-dir` 托管单文件 `demo/index.html`。
  - `PortalServer` 支持 WSS（`PlainWs`/`SslWs` 与 `SslHttpUpgradeSession`）、集群注册 `ssl=true` 上报，以及 `--management-api-tls` HTTPS Token 校验客户端。
- **运维脚本与零构建浏览器 Demo**：
  - 新增 `scripts/gen_dev_certs.sh`（生成含 SAN `localhost`/`127.0.0.1` 的自签名开发证书）。
  - 新增单文件 `demo/index.html`（内联 CSS/JS，仓库保持 0 个 `.js` 文件），支持 WebCrypto MAuth、`ws://`/`wss://` 登录、合成画布或摄像头推流、SFU/MCU `mix` 订阅、静音与聊天。
  - 更新 `scripts/start_framedag.sh` 支持 `FRAMEDAG_TLS_CERT`/`FRAMEDAG_TLS_KEY`/`FRAMEDAG_DEMO_DIR`/`FRAMEDAG_STUN_*`/`FRAMEDAG_TURN_*`。

---

## 7. P1 工程化、可靠性与可观测性（当前已落地）

- **Prometheus `/metrics` 指标与独立 HTTP 端点（`source/core/common/Metrics.{h,cpp}`）**：
  - 新增 `framedag_base::MetricsRegistry`（Counter / Gauge 文本 Exposition 格式）与 `framedag_base::MetricsHttpServer`（`GET /metrics` 与 `GET /health`）。
  - `ManagementApiServer` 与 `PortalServer`（明文与 TLS 升级会话）直接暴露 `GET /metrics` 并接入核心业务计数器/仪表；`framedag_cluster_manager`、`framedag_webrtc_agent`、`framedag_audio_agent`、`framedag_video_agent`、`framedag_conference_agent` 支持 `--metrics-port <port>` 启动独立指标服务。
- **集群 Worker 可靠性（`source/cluster_manager/cpp/ClusterWorkerClient.{h,cpp}`）**：
  - 抽象静态库 `framedag_cluster_client`，封装 `KeepAlive` 后台心跳线程、动态 `loadProvider` 负载上报、心跳失败自动重新 `Join`（记录 `rejoinCount()`）以及停止时 `Quit`。
  - 接入 `webrtc`/`audio`/`video`/`conference`（新增 `--cluster` 与 `--worker-id` 参数，同步更新 `scripts/start_framedag.sh`）以及 `PortalServer`。
- **Portal WebSocket `relogin` 会话恢复（`source/portal/cpp/PortalServer.{h,cpp}`）**：
  - 在 `login` 与 `refreshReconnectionTicket` 时持久化 `TicketSessionRecord`；收到 `event="relogin"` 时校验 HMAC-SHA256 `reconnectionTicket` 签名与过期时间，通过 `ConferenceAgent::Join` 以原 `participantId` 恢复会话并刷新票据，同步递增 `framedag_portal_relogins_total`。
- **零转码 `MediaRecorder` 与硬件编码探测（`source/core/framedag_base/`）**：
  - 新增 `MediaRecorder`（依赖 `libavformat`），支持 MKV / WebM / fragmented MP4（`frag_keyframe+empty_moov+default_base_moof`）封装 VP8/VP9/H.264/H.265/AV1 与 Opus/PCMU/PCMA；对于 MP4 内的 H.264/H.265 自动提取 Annex-B 参数集（SPS/PPS/VPS）填充 `codecpar->extradata` 以生成有效 `avcC`/`hvcC` 盒，并由 `libavformat` 完成单次包格式转换。
  - `FFmpegFrameEncoder` 新增 `HwAccelMode`（`SoftwareOnly`/`Auto`/`Vaapi`/`Nvenc`）及 `FRAMEDAG_HW_ACCEL` 环境变量探测，按候选顺序尝试 NVENC/VAAPI 并在不可用时回退至软件编码器（默认 `SoftwareOnly` 避免无硬件环境噪音）。
- **Sanitizers、GitHub Actions CI 与验证**：
  - 根 `CMakeLists.txt` 新增 `FRAMEDAG_ENABLE_SANITIZERS`（仅作用于宿主 C++20 目标，避免影响 ABI 隔离的 `rtc_adapter`）。
  - 新增 `.github/workflows/ci.yml`，覆盖 WebRTC M161 缓存、Ninja Release 构建、CTest、零 JS 与 `libframedag_rtc_adapter.so` 符号检查，以及 `FRAMEDAG_ENABLE_SANITIZERS=ON` 任务。
  - 新增 `tests/core/test_p1_media_and_metrics.cpp` 与 `tests/control/test_p1_reliability.cpp`；全量 **22/22（100%）** CTest 测试通过，仓库 `.js`/`package.json`/`binding*.gyp` 数为 0，`libframedag_rtc_adapter.so` 仅导出 `CreateRtcAdapter` 与 `DestroyRtcAdapter`。

---

## 8. 扩展模块轻量化重建与解耦微服务（当前已落地）

- **服务端录制 `recording`（`source/agent/recording/cpp/`，`framedag_recording_agent`，默认端口 `50055`）**：
  - 定义 `source/protos/recording_agent.proto`，基于 `InternalClient`（支持 TLS 与音视频同源去重）+ `MediaRecorder`（MKV/MP4/WebM 无转码封装）。
  - 支持 `StartRecording`/`StopRecording`/`GetRecording`/`ListRecordings` RPC 及 Prometheus 指标 `framedag_recording_sessions_total`/`framedag_recording_sessions_active`。
- **推拉流 `streaming` + WHIP/WHEP（`source/agent/streaming/cpp/`，`framedag_streaming_agent`，默认端口 `50056`）**：
  - 定义 `source/protos/streaming_agent.proto`；`StreamingMuxer` 支持 RTMP/FLV、HLS、MPEG-TS、MKV、fMP4 推流；`StreamingDemuxer` 支持 RTSP/RTMP/本地文件拉流（自动 `h264_mp4toannexb`/`hevc_mp4toannexb` 与本地文件 20ms 发包节流）。
  - `PortalServer` 新增 [`WhipWhepHandler`](source/portal/cpp/WhipWhepHandler.h)，在 HTTP/HTTPS 同端口提供 `POST/PATCH/DELETE/OPTIONS /whip` 与 `/whep` 端点（异步线程执行 gRPC 与 Answer SDP 等待，不阻塞 `io_context`）。
- **跨集群级联 `cascading`（`source/agent/conference/cpp/CascadeBridge.{h,cpp}`）**：
  - `conference_agent.proto` 新增 `GetStreamInternalAddress`/`StartCascade`/`StopCascade`/`GetCascades` RPC。
  - `CascadeBridge` 延迟启动 `InternalServer`（支持 TLS），通过 `CascadeRelay`（`FrameDestination` + `FrameSource`）双向转发媒体帧与关键帧反馈。
- **解耦 AI 分析微服务 `analytics`（`source/agent/analytics/cpp/`，`framedag_analytics_agent`，默认端口 `50057`）**：
  - 定义 `source/protos/analytics_agent.proto`；通过 `InternalClient` 拉流并用 `FFmpegFrameDecoder`/`AudioDecoder` 解码为 `I420Buffer`/48kHz PCM，提供 `IVideoAnalyzer`、`IAudioAnalyzer` 与 `AnalyticsPluginRegistry` 便于接入 ONNX Runtime / TensorRT / Whisper。
  - 内置 `motion`（帧间 Y 平面 SAD 运动检测）与 `audio-energy`（RMS dBFS 语音活动检测），通过 `ListenToEvents` gRPC 流推送事件。
- **解耦 SIP 网关 `sip`（`source/agent/sip/cpp/`，`framedag_sip_gateway`，默认 gRPC `50058` / SIP UDP `5060`）**：
  - 定义 `source/protos/sip_gateway.proto`；零 `libre` 依赖纯 C++20 实现 RFC 3261 `SipMessage`（含 MD5 Digest 认证与 SDP 构建/解析）与 `SipRtpBridge`（RFC 3550 + RFC 6184 FU-A 分片重组，`::poll` 50ms 退出防阻塞）。
  - 支持 `REGISTER`/`OPTIONS`/`INVITE`/`ACK`/`BYE`、呼入/呼出双向 RTP 桥接及 `InternalServer` 入站接入。
- **控制面打通、运维脚本与验证**：
  - `MediaAgentBridge`、`ConferenceAgentService`（`AddStreamingIn`、`AddServerSideSubscription`、`DeleteSubscription`、`makeSipCall`/`endSipCall`/`GetSipCalls`、`StartCascade`/`StopCascade`）与 `ManagementApiServer`（`/v1/rooms/:room/{recordings,streaming-ins,streaming-outs,analytics,sipcalls,cascades}`）全部打通。
  - `scripts/start_framedag.sh` 扩展为管理全部 **11 个独立 C++20 服务**。
  - 新增 `tests/extensions/` 5 个端到端测试套（`test_recording_agent`、`test_streaming_and_whip_whep`、`test_cascading`、`test_analytics_agent`、`test_sip_gateway`）；全量 **27/27（100%）** CTest 测试通过（8.43s），零 `.js`/`package.json`/`binding*.gyp` 文件，`libframedag_rtc_adapter.so` 仅导出 `CreateRtcAdapter` 与 `DestroyRtcAdapter`。

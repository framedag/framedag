# OWT-Server 纯 C++20 与 WebRTC M161 架构重构蓝图

## 1. 现状审计

当前仓库（`owt-server`）存在以下核心技术债务：

| 维度 | 现状 | 问题 |
| --- | --- | --- |
| **WebRTC 版本** | 同时依赖 **M59**（`59-server`）和 **M88**（`88-sdk`）两套定制分支 | 双版本并存、大量私有补丁、缺少现代 C++20/H.265/AV1 支持、存在已知安全漏洞 |
| **WebRTC 传输层** | 依赖 `Licode/erizo` + `node-gyp` 绑定（`source/agent/webrtc/rtcConn`） | 代码陈旧、强耦合 Node.js NAN/V8、难以独立演进 |
| **运行时与语言** | 176 个 `.js` 文件（约 50,633 行）+ 14 个 `node-gyp` C++ Addon + 353 个 `.c/.cc/.cpp/.h`（约 56,960 行） | Node.js / C++ 跨边界调用开销大、部署依赖复杂（nvm / npm / node-gyp / RabbitMQ / MongoDB） |
| **构建系统** | `scripts/build.js` + 22 个 `binding.gyp` + 遗留 `source/core/CMakeLists.txt`（CMake 2.8 / C++11） | 无法使用现代 C++20 特性与统一依赖管理 |
| **内部通信** | 混用 RabbitMQ/AMQP 与 gRPC proto | 运维组件重、延迟较高；仓库已有 17 个 `.proto` 定义未充分利用 |
| **日志与基础库** | `log4cxx` + 大量 `boost::thread` / `boost::scoped_ptr` / `boost::asio::io_service` | 接口过时，Boost 1.83+ 已移除旧式 API |

---

## 2. 目标纯 C++20 架构

```mermaid
flowchart TB
    Client["Web / Native 客户端 (WebRTC + WebSocket + HTTP REST)"]
    MgmtClient["管理端 (HTTP REST)"]

    subgraph ControlPlane["控制面 (纯 C++20 / libstdc++ / gRPC)"]
        Portal["portal (WebSocket + OWT JSON 信令网关)"]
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
        OwtBase["owt_base (MediaFramePipeline / FFmpeg 6 / libyuv / Selectors)"]
        OwtCommon["owt_common (spdlog / io_context / steady_timer / RTP 工具)"]
        OwtProtos["owt_protos (gRPC + Protobuf C++20)"]
        RtcAdapter["libowt_rtc_adapter.so (ABI 隔离边界 / Clang + libc++)"]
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

    WebRTC --> OwtBase
    Audio --> OwtBase
    Video --> OwtBase
    OwtBase --> OwtCommon
    OwtBase --> RtcAdapter
    RtcAdapter --> WebRTCLib
    ControlPlane --> OwtProtos
    MediaPlane --> OwtProtos
```

### 核心技术栈选型
- **语言与构建**：C++20（`CMAKE_CXX_STANDARD 20`）+ CMake 3.25+ + Ninja，彻底移除 Node.js / `node-gyp` / `nvm`。
- **WebRTC 引擎**：统一升级到 **Shiguredo `webrtc-build` M161**（`m161.8219.0.0`，`ubuntu-24.04_x86_64`，原生支持 H.265 与 C++20）。
- **编解码与图像处理**：全面移除遗留 WebRTC M59 依赖，使用系统 **FFmpeg 6.1**（`libavcodec` / `libavutil` / `libswscale`）+ **libyuv** + **libopus** + 原生 C++20 `I420Buffer`。
- **内部 RPC**：复用现有 `source/protos/*.proto`，使用 **gRPC C++20**（完全移除 RabbitMQ/AMQP）。
- **外部协议**：标准 **WebSocket + HTTP REST**，兼容 OWT JSON 消息负载结构（不强求 Socket.IO 握手协议）。
- **日志与并发**：`spdlog` 替代 `log4cxx`；`std::shared_mutex`、`std::mutex`、`std::thread`、`boost::asio::io_context`、`boost::asio::steady_timer` 替代旧式 Boost 接口。

---

## 3. WebRTC M161 统一升级与 ABI 隔离设计

现代上游 `libwebrtc.a` 使用 Chromium 自带的 **Clang + `libc++`（`std::__Cr::`）+ BoringSSL + Abseil** 编译；而 Ubuntu 24.04 上的系统库（`libgrpc++`、`libprotobuf`、`libavcodec`、`libspdlog`、`libgtest`、`libssl`）均基于 **GCC + `libstdc++` + OpenSSL 3**。若直接静态链接，会出现严重的：
1. `std::__Cr::` 与 `std::__cxx11::` STL ABI 冲突；
2. BoringSSL 与 OpenSSL 3 符号冲突；
3. Abseil / protobuf 版本冲突。

因此采用 **严格的动态库 ABI 隔离边界**：

| 层级 | 编译器与标准库 | 导出/依赖控制 |
| --- | --- | --- |
| **`libowt_rtc_adapter.so`** | Clang + Chromium 匹配 `libc++`（`std::__Cr::`）+ `lld` | `-fvisibility=hidden -fvisibility-inlines-hidden -Wl,-Bsymbolic -Wl,--exclude-libs,ALL -Wl,--version-script=rtc_adapter.map -nostdlib++` |
| **公共头文件 `MediaFrameDefs.h` & `RtcAdapter.h`** | 双编译器兼容（C++20） | 严格使用 POD / C 兼容结构体与虚接口，**零 STL 容器 / `std::string` / Boost / WebRTC 头文件跨边界** |
| **宿主层（`owt_common` / `owt_protos` / `owt_base` / 服务 / 测试）** | GCC 13 + `libstdc++` | 仅通过 `OWT_RTC_ADAPTER_API` 调用 `rtc_adapter::*`，与 OpenSSL 3 / gRPC / FFmpeg 6 零冲突 |

---

## 4. 模块保留与剔除矩阵

| 模块 | 决策 | 说明 |
| --- | --- | --- |
| `source/protos` (核心 10 个 `.proto`) | **保留并升级** | `format`, `access_agent`, `process_agent` 保留在 `package owt;` 并通过 `import public` 传递导出；7 个服务 proto（`cluster_manager`, `conference_agent`, `webrtc_agent`, `audio_agent`, `video_agent`, `node_manager`, `internal`）按服务划分子包（如 `owt.webrtc_agent`），消除原 Node.js 分root加载时的同名消息冲突 |
| `source/core/common` | **保留并重构** | `spdlog` 日志、`io_context`、`steady_timer`、RTP/RTCP 工具 |
| `source/core/rtc_adapter` | **保留并升级** | 升级至 WebRTC M161，封装为 ABI 隔离动态库 `libowt_rtc_adapter.so` |
| `source/core/owt_base` | **保留并重构** | 剥离 M59，引入原生 `I420Buffer`、FFmpeg 6 编解码器、`libyuv` 转换器、现代 C++20 流水线与选择器 |
| `webrtc_agent` | **Phase 2 迁移** | 替换 Licode/erizo 为现代 ICE/DTLS/SRTP + SDP 引擎 + gRPC 服务 |
| `audio_agent` | **Phase 3 迁移** | 原生 PCM 混音 + FFmpeg/`libopus` + gRPC 服务 |
| `video_agent` | **Phase 3 迁移** | `SoftVideoCompositor` + `FFmpegFrameEncoder/Decoder` + gRPC 服务 |
| `cluster_manager` | **Phase 4 迁移** | C++20 gRPC 集群注册、心跳与负载调度 |
| `conference_agent` | **Phase 4 迁移** | C++20 gRPC 房间、流、订阅、布局状态机 |
| `management_api` | **Phase 4 迁移** | C++20 HTTP REST API + SQLite/MongoDB 适配 |
| `portal` | **Phase 5 迁移** | C++20 WebSocket + OWT JSON 信令网关 |
| `sip`, `sip_portal`, `analytics`, `quic`, `streaming`, `recording`, `cascading`, `stream_service`, `management_console` | **剔除** | 边缘/历史模块不纳入纯 C++20 重构范围 |

---

## 5. 五阶段实施路线图

- **Phase 1（当前已落地）**：
  - 建立 CMake 3.25+ / Ninja / C++20 工程骨架与 `scripts/fetch_webrtc.sh`（自动拉取 Shiguredo WebRTC M161 与匹配 `libc++` / Clang）。
  - 编译核心 10 个 `.proto` 为 `owt_protos`（gRPC C++20）。
  - 现代化 `owt_common`（`spdlog`、`io_context`、`steady_timer`）。
  - 将 `rtc_adapter` 升级到 WebRTC M161，构建 ABI 隔离的 `libowt_rtc_adapter.so`（通过 `nm -D` 验证仅导出 `rtc_adapter::*`）。
  - 剥离 M59，现代化 `owt_base`（`MediaFrameDefs.h`、原生 `I420Buffer`/`I420BufferManager`、`FrameConverter`、`FFmpegFrameDecoder`、新增 `FFmpegFrameEncoder`、`SsrcGenerator`、`AudioRanker`、`VideoQualitySwitch`）。
  - 通过 GoogleTest 验证流水线、FFmpeg 6 编解码闭环、跨 ABI 边界的 WebRTC M161 真实 RTP 收发帧重组与 Protobuf/gRPC。
- **Phase 2（WebRTC 接入层 — 当前已落地）**：
  - 现代化 `source/core/owt_base/internal/`（`TransportBase`, `TransportServer`, `TransportClient`, `InternalServer`, `InternalClient`）至纯 C++20 `io_context`/TLS/TCP。
  - 在 `source/agent/webrtc/cpp/` 实现去 Licode/Node.js 的纯 C++20 栈：`DtlsSrtpTransport`（OpenSSL 3 DTLS 1.2 + ECDSA P-256 指纹校验 + `libsrtp2`）、`IceTransport`（`libnice` + 共享 GLib `GMainLoop`）、`SdpEngine`（Unified Plan 解析/协商/序列化）、`WebRtcTransport`（动态 PT 映射 + WebRTC M161 `rtc_adapter` 媒体桥接）。
  - 实现 `WebRtcAgentService`（全部 12 个 `owt.webrtc_agent.WebRTCAgent` gRPC 接口与流式通知）、`WebRtcAgentConfig`（`toml++`）与独立可执行文件 `owt_webrtc_agent`。
  - 通过 `tests/webrtc/` 5 个测试套验证 SDP、DTLS-SRTP、Internal TCP、真实 UDP/ICE/DTLS/SRTP/VP8/Opus 端到端回环与 gRPC 全生命周期。
- **Phase 3（MCU 媒体处理 — 当前已落地）**：
  - 在 `source/agent/audio/cpp/` 实现纯 C++20 `audio_agent`：`AudioCodec`（`libopus` + G.711 PCMU/PCMA + PCM + FFmpeg 6 `AVChannelLayout`/`swr_alloc_set_opts2` 回退）、`AudioMixerEngine`（20ms 混音线程、基于 `ownerId` 的回声消除 mix-minus、VAD 能量检测）、`AudioAgentConfig`（`toml++`）、`AudioAgentService`（全部 17 个 `owt.audio_agent.AudioAgent` gRPC 接口与 `onAudioActiveness` 流式通知）及独立可执行文件 `owt_audio_agent`。
  - 在 `source/agent/video/cpp/` 实现纯 C++20 `video_agent`：`VideoLayoutEngine`（动态网格、模板、区域切换与 `setPrimary`）、`SoftVideoCompositor`（纯 C++20 + `I420Buffer` + `libyuv::I420Scale`，零 WebRTC/Boost 依赖，支持 Crop/Letterbox 与偶数对齐）、`VideoMixerEngine`（FFmpeg 6 解码/合屏/编码、`OutputFeedbackProxy` 关键帧与码率反馈透传）、`VideoAgentConfig`、`VideoAgentService`（全部 20 个 `owt.video_agent.VideoAgent` gRPC 接口与 `onVideoLayoutChange` 流式通知）及独立可执行文件 `owt_video_agent`。
  - 通过 `tests/mcu/` 5 个测试套验证 Opus/G.711 编解码、mix-minus 与 VAD、视频合屏色块与 VP8 闭环、Audio/Video gRPC 生命周期及三代理（Audio + Video + WebRTC）跨进程内部 TCP 媒体转发（全部 14/14 测试通过）。
- **Phase 4（控制面服务 — 当前已落地）**：
  - 在 `source/cluster_manager/cpp/` 实现纯 C++20 `cluster_manager`：全部 13 个 `owt.cluster_manager.ClusterManager` gRPC 接口、6 种调度策略（`least-used`/`most-used`/`last-used`/`round-robin`/`randomly-pick`/`weight-robin`）、区域/ISP/视频编解码能力匹配、任务预留与可中断心跳超时驱逐，以及独立可执行文件 `owt_cluster_manager`。
  - 在 `source/agent/conference/cpp/` 实现纯 C++20 `conference_agent`：房间/参与者/流/订阅/混流视图状态机、OAM gRPC 接口、基于 `MediaAgentBridge` 的 `ClusterManager`/`WebRtcAgent`/`AudioAgent`/`VideoAgent` 实时编排与 `onTransportProgress`/SDP/布局/VAD 通知中继，以及独立可执行文件 `owt_conference_agent`。
  - 在 `source/management_api/cpp/` 实现纯 C++20 `management_api`：Boost.Beast HTTP/1.1 REST 服务、OpenSSL 3 HMAC-SHA256 `MAuth` 认证、SQLite 3 持久化（services/rooms/一次性签名 token）、通过 gRPC 代理至 `ConferenceAgent` 的房间实时 OAM 接口，以及独立可执行文件 `owt_management_api`。
  - 通过 `tests/control/` 3 个测试套验证集群调度与心跳驱逐、五服务（ClusterManager + WebRTC + Audio + Video + Conference）全链路编排、MAuth/SQLite 与 HTTP REST → gRPC OAM 代理（全部 17/17 测试通过）。
- **Phase 5（信令网关、打包与清理 — 当前已落地）**：
  - 在 `source/portal/cpp/` 实现纯 C++20 `portal`：Boost.Beast RFC 6455 WebSocket + `strand` 串行发送队列、同端口 HTTP `GET /health`、通过 `ManagementApiServer` 校验一次性签名 Token（支持离线 HMAC 回退）、`ClusterManager` 调度与注册、完整 OWT JSON 信令事件（`login`/`logout`/`refreshReconnectionTicket`/`text`/`publish`/`unpublish`/`subscribe`/`unsubscribe`/`soac`/`stream-control`/`subscription-control`）及 `ConferenceAgent` 通知推送，产出独立二进制 `owt_portal`（默认 `8080`）。
  - 在 `tests/portal/test_portal_e2e.cpp` 完成七服务（ClusterManager + WebRtcAgent + AudioAgent + VideoAgent + ConferenceAgent + ManagementApi + Portal）全链路端到端集成测试（HTTP MAuth 建房/签发 Token → Token 防重放 → WebSocket 登录/聊天/发布/真实 SDP Answer 中继/订阅 SFU 与 MCU 混流/流控/登出）。
  - 提供多阶段 `docker/Dockerfile`、`scripts/start_owt_cpp.sh`、`deploy/systemd/owt-server.service` 与更新后的 `README.md`。
  - 彻底清理全部遗留 Node.js（`.js`、`package.json`、`binding*.gyp`）、被剔除边缘模块（`sip`/`quic`/`recording`/`streaming`/`analytics` 等）与 M59/MSDK/VCM/Licode/补丁文件，仓库内 `.js`/`binding*.gyp`/`package.json` 数量清零。
  - 清理 `build/` 后从零全量构建，18/18 CTest 测试通过，7 个独立二进制与 `libowt_rtc_adapter.so` ABI 隔离边界全部验证通过。

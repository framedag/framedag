<p align="center">
  <img src="brand/framedag-mark.svg" alt="FrameDAG" width="76" height="76" />
</p>

# FrameDAG

**C++20 WebRTC & Media Server** · [framedag.com](https://framedag.com)

FrameDAG 是一个纯 **C++20** 重构的实时音视频与 WebRTC 媒体服务器，彻底移除 Node.js、`node-gyp`、`RabbitMQ` 与 legacy WebRTC M59/M88，统一升级至 **Shiguredo WebRTC M161** 并通过 ABI 隔离动态库 `libframedag_rtc_adapter.so` 集成。平台覆盖 SFU/MCU、服务端录制、推流/拉流、跨集群级联、SIP 网关与独立 AI 分析服务，并可与 [`framedag-platform`](https://github.com/framedag/framedag-platform) 视觉算法平台通过标准 WHIP/WHEP/REST 对接。品牌标识与技术命名规范见 [`BRAND.md`](BRAND.md)。

详细架构设计与五阶段重构记录请参阅 [`doc/cpp20_architecture_refactor.md`](doc/cpp20_architecture_refactor.md)。

## 核心与扩展服务（11 个独立 C++20 二进制）

| 服务 | 默认端口 | 协议 | 目录 |
| --- | --- | --- | --- |
| `framedag_cluster_manager` | `10080` | gRPC | `source/cluster_manager/cpp/` |
| `framedag_webrtc_agent` | `50051` | gRPC + Trickle ICE / TURN / DTLS-SRTP | `source/agent/webrtc/cpp/` |
| `framedag_audio_agent` | `50052` | gRPC + Internal TCP(S) | `source/agent/audio/cpp/` |
| `framedag_video_agent` | `50053` | gRPC + Internal TCP(S) | `source/agent/video/cpp/` |
| `framedag_conference_agent` | `50054` | gRPC + Cascade Internal TCP(S) | `source/agent/conference/cpp/` |
| `framedag_recording_agent` | `50055` | gRPC + Internal TCP(S) → MKV/MP4/WebM | `source/agent/recording/cpp/` |
| `framedag_streaming_agent` | `50056` | gRPC + FFmpeg 6 RTMP/HLS/FLV/RTSP | `source/agent/streaming/cpp/` |
| `framedag_analytics_agent` | `50057` | gRPC + 解耦插件接口（Internal TCP(S)） | `source/agent/analytics/cpp/` |
| `framedag_sip_gateway` | `50058` / UDP `5060` | gRPC + RFC 3261 SIP/RTP | `source/agent/sip/cpp/` |
| `framedag_management_api` | `3000` | HTTP(S)/1.1 REST (JWT/OIDC + SQLite 3 + CORS + Demo) | `source/management_api/cpp/` |
| `framedag_portal` | `8080` | RFC 6455 WS/WSS + HTTP(S) WHIP/WHEP | `source/portal/cpp/` |

## P0 生产加固特性

- **Trickle ICE & TURN 中继**：`libnice` `new-candidate-full` 实时候选推送与去重、`end-of-candidates` 支持、`nice_agent_set_relay_info`（UDP/TCP/TLS）。
- **浏览器互通、Simulcast、RTCP 反馈与 H.265/AV1**：支持省略 `a=ssrc:` 的动态 SSRC 绑定、按实际协商 PT 发送、`a=rid:` / `a=simulcast:` 解析与协商、即时 RFC 4585 RTCP PLI、`nack`/`pli`/`fir`/`goog-remb`/`transport-cc`/`abs-send-time` 协商，以及 FFmpeg 6 + WebRTC M161 的 **H.265 (HEVC)** 与 **AV1** 端到端媒体链路。
- **TLS / HTTPS / WSS & Internal TCP TLS**：`TransportServer`/`TransportClient`/`InternalServer`/`InternalClient` 支持 OpenSSL 3 TLS 加密；`framedag_management_api` 支持 HTTPS、CORS/`OPTIONS` 预检及单文件 Demo 托管；`framedag_portal` 支持 WSS 与 HTTPS Token 校验。
- **零构建单文件浏览器 Demo**：[`demo/index.html`](demo/index.html)（内联 CSS/JS，仓库保持 0 个 `.js` 文件），支持 API Key / JWT 鉴权、建房、Token、`ws://`/`wss://` 登录、摄像头或合成画布推流、SFU/MCU `mix` 订阅、静音与聊天。
- **English / 简体中文双语界面**：浏览器 Demo 与 React Management Console 默认英文，支持界面语言切换并持久化到 `localStorage`（`framedag_locale`）；Console 文案集中在 `source/management_console/src/i18n/zh.ts`。

## P1 工程化、可靠性与可观测性

- **Prometheus `/metrics` 与健康检查**：`framedag_base::MetricsRegistry` + `framedag_base::MetricsHttpServer` 为 `cluster_manager`、`webrtc_agent`、`audio_agent`、`video_agent`、`conference_agent` 提供 `--metrics-port <port>`；`framedag_management_api` 与 `framedag_portal` 内置 `/metrics` 路由（覆盖 HTTP 请求、建房/签发与校验 Token、WS 连接、消息与 `relogin` 指标）。
- **集群心跳、负载上报与断线自动重连**：`framedag_cluster_client`（`ClusterWorkerClient`）实现可中断 `KeepAlive` 心跳循环、基于 `loadProvider` 的负载上报、`KeepAlive` 失败自动 `Join` 重注册及优雅 `Quit` 退出，接入 `webrtc`/`audio`/`video`/`conference` 与 `portal`（支持 `--cluster` 与 `--worker-id`）。
- **Portal WebSocket `relogin` 断线重连**：支持基于 HMAC-SHA256 签名 `reconnectionTicket` 的校验、过期检查与 `event="relogin"` 会话恢复（保留原 `participantId` 并签发新票据）。
- **零转码 `MediaRecorder`（`libavformat`）**：原生支持 **MKV / WebM / fragmented MP4** 容器直接复用封装（VP8/VP9/H.264/H.265/AV1 + Opus/PCMU/PCMA），自动从 Annex-B 关键帧提取 SPS/PPS/VPS 写入 MP4 `extradata` 并保持 PTS 单调递增。
- **硬件编码器自动探测与软编回退**：`FFmpegFrameEncoder` 支持通过 `FRAMEDAG_HW_ACCEL=auto|vaapi|nvenc`（或 `setHwAccelMode`）探测 NVENC/VAAPI 编码器，不可用时无缝回退至 `libvpx`/`libvpx-vp9`/`libx264`/`libx265`/`libaom-av1`/`libsvtav1`。
- **Sanitizers 与 CI 流水线**：根 `CMakeLists.txt` 提供 `-DFRAMEDAG_ENABLE_SANITIZERS=ON`（宿主 C++20 目标启用 ASan + UBSan，`libframedag_rtc_adapter.so` 保持隔离）；新增 [`.github/workflows/ci.yml`](.github/workflows/ci.yml) 执行 Release 构建、CTest、零 JS 与 ABI 符号检查及 Sanitizers 任务。

## 扩展模块（轻量化重建与解耦微服务）

- **`recording`（[`framedag_recording_agent`](source/agent/recording/cpp/)）**：基于 `InternalClient` + `MediaRecorder` 的服务端无转码录制服务，支持单流或 MCU 合流封装为 MKV/MP4/WebM，支持 `ConferenceAgent::AddServerSideSubscription("recording")` 与 REST `/v1/rooms/:room/recordings`。
- **`streaming` + WHIP/WHEP（[`framedag_streaming_agent`](source/agent/streaming/cpp/) + [`WhipWhepHandler`](source/portal/cpp/WhipWhepHandler.h)）**：基于 FFmpeg 6 `libavformat` 支持 RTMP/FLV、HLS、MPEG-TS、MKV、fMP4 推流以及 RTSP/RTMP/本地文件拉流（自动 `h264_mp4toannexb` / `hevc_mp4toannexb`）；Portal 原生提供 HTTP(S) `POST/PATCH/DELETE/OPTIONS /whip` 与 `/whep` 端点。
- **`cascading`（[`CascadeBridge`](source/agent/conference/cpp/CascadeBridge.h)）**：在 `conference_agent` 中提供跨集群 `InternalServer`/`InternalClient`（支持 TLS）流级联中继与 `GetStreamInternalAddress`/`StartCascade`/`StopCascade`/`GetCascades` RPC 及 REST `/v1/rooms/:room/cascades`。
- **`analytics`（解耦外部微服务 [`framedag_analytics_agent`](source/agent/analytics/cpp/)）**：通过 `InternalClient` 拉流并解码为 `I420Buffer`/PCM，提供 `IVideoAnalyzer` / `IAudioAnalyzer` 与 `AnalyticsPluginRegistry` 便于接入外部 ONNX Runtime / TensorRT / Whisper，内置 `motion` 与 `audio-energy` 分析器并通过 `ListenToEvents` 推送事件。
- **`sip`（解耦外部网关 [`framedag_sip_gateway`](source/agent/sip/cpp/)）**：纯 C++20 轻量化 RFC 3261 UDP SIP + RFC 3550/6184 RTP 网关（零 `libre` 依赖），支持 `REGISTER`/`OPTIONS`/`INVITE`/`ACK`/`BYE`、呼入/呼出双向媒体桥接与 `InternalServer` 接入。

## 构建与测试（Ubuntu 24.04）

```bash
# 1. 拉取 WebRTC M161 及匹配的 Clang / libc++
./scripts/fetch_webrtc.sh

# 2. CMake + Ninja 构建
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# 3. 运行全部单元测试与端到端集成测试
ctest --test-dir build --output-on-failure --verbose --timeout 45
```

## 运行

### 明文开发模式

```bash
./scripts/start_framedag.sh start
# 访问浏览器 Demo: http://127.0.0.1:3000/
./scripts/start_framedag.sh status
./scripts/start_framedag.sh stop
```

### HTTPS / WSS + TURN 模式

```bash
# 1. 生成自签名开发证书 (SAN: localhost, 127.0.0.1)
./scripts/gen_dev_certs.sh certs

# 2. 启用 TLS 与可选 STUN/TURN 启动
FRAMEDAG_TLS_CERT="$PWD/certs/cert.pem" \
FRAMEDAG_TLS_KEY="$PWD/certs/key.pem" \
FRAMEDAG_STUN_SERVER="stun.example.com" FRAMEDAG_STUN_PORT="3478" \
FRAMEDAG_TURN_SERVER="turn.example.com" FRAMEDAG_TURN_PORT="3478" \
FRAMEDAG_TURN_USER="user" FRAMEDAG_TURN_PASS="pass" FRAMEDAG_TURN_TRANSPORT="udp" \
./scripts/start_framedag.sh start
# 访问浏览器 Demo: https://127.0.0.1:3000/
```

Docker 多阶段构建与 systemd 单元分别位于 `docker/Dockerfile` 与 `deploy/systemd/framedag.service`。

## 许可证

Apache-2.0（见 [`LICENSE`](LICENSE)）。

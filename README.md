<p align="center">
  <img src="brand/framedag-mark.svg" alt="FrameDAG" width="76" height="76" />
</p>

# FrameDAG

**C++20 WebRTC & Media Server** · [framedag.com](https://framedag.com)

FrameDAG 是一个纯 **C++20** 重构的实时音视频与 WebRTC 媒体服务器，彻底移除 Node.js、`node-gyp`、`RabbitMQ` 与 legacy WebRTC M59/M88，统一升级至 **Shiguredo WebRTC M161** 并通过 ABI 隔离动态库 `libframedag_rtc_adapter.so` 集成。平台覆盖 SFU/MCU、服务端录制、推流/拉流、跨集群级联与 SIP 网关，并可与 [`framedag-platform`](https://github.com/framedag/framedag-platform) 视觉算法平台通过标准 WHIP/WHEP/REST 对接。品牌标识与技术命名规范见 [`BRAND.md`](BRAND.md)。

详细架构设计与五阶段重构记录请参阅 [`doc/cpp20_architecture_refactor.md`](doc/cpp20_architecture_refactor.md)。

## 媒体核心服务（8 个独立 C++20 二进制）

| 服务 | 默认端口 | 协议 | 目录 |
| --- | --- | --- | --- |
| `framedag_cluster_manager` | `10080` | gRPC | `source/cluster_manager/cpp/` |
| `framedag_webrtc_agent` | `50051` | gRPC + Trickle ICE / TURN / DTLS-SRTP | `source/agent/webrtc/` |
| `framedag_audio_agent` | `50052` | gRPC + Internal TCP(S) | `source/agent/audio/` |
| `framedag_video_agent` | `50053` | gRPC + Internal TCP(S) | `source/agent/video/` |
| `framedag_media_hub` | `50054` | gRPC + Cascade Internal TCP(S) | `source/agent/media_hub/` |
| `framedag_recording_agent` | `50055` | gRPC + Internal TCP(S) → MKV/MP4/WebM | `source/agent/recording/` |
| `framedag_streaming_agent` | `50056` | gRPC + FFmpeg 6 RTMP/HLS/FLV/RTSP | `source/agent/streaming/` |
| `framedag_sip_gateway` | `50058` / UDP `5060` | gRPC + RFC 3261 SIP/RTP | `source/agent/sip/` |

## P0 生产加固特性

- **Trickle ICE & TURN 中继**：`libnice` `new-candidate-full` 实时候选推送与去重、`end-of-candidates` 支持、`nice_agent_set_relay_info`（UDP/TCP/TLS）。
- **浏览器互通、Simulcast、RTCP 反馈与 H.265/AV1**：支持省略 `a=ssrc:` 的动态 SSRC 绑定、按实际协商 PT 发送、`a=rid:` / `a=simulcast:` 解析与协商、即时 RFC 4585 RTCP PLI、`nack`/`pli`/`fir`/`goog-remb`/`transport-cc`/`abs-send-time` 协商，以及 FFmpeg 6 + WebRTC M161 的 **H.265 (HEVC)** 与 **AV1** 端到端媒体链路。
- **Internal TCP TLS**：`TransportServer`/`TransportClient`/`InternalServer`/`InternalClient` 支持 OpenSSL 3 TLS 加密；管理面 HTTPS/WSS 由 `framedag-edge` 提供。
- **边缘接入与管理面**：Portal、Management API、Management Console 与浏览器 Demo 已拆分至独立仓库 `framedag-edge`（同级目录 `../framedag-edge`），通过 Cluster Manager、MediaHub gRPC 与内部 Token/JWKS 契约与媒体核心协作。

## P1 工程化、可靠性与可观测性

- **Prometheus `/metrics` 与健康检查**：`framedag_base::MetricsRegistry` + `framedag_base::MetricsHttpServer` 为 `cluster_manager`、`webrtc_agent`、`audio_agent`、`video_agent`、`media_hub` 提供 `--metrics-port <port>`；Management API / Portal 的 `/metrics` 指标由 `framedag-edge` 仓库提供。
- **集群心跳、负载上报与断线自动重连**：`framedag_cluster_client`（`ClusterWorkerClient`）实现可中断 `KeepAlive` 心跳循环、基于 `loadProvider` 的负载上报、`KeepAlive` 失败自动 `Join` 重注册及优雅 `Quit` 退出，接入 `webrtc`/`audio`/`video`/`media_hub`（支持 `--cluster` 与 `--worker-id`）。
- **Portal WebSocket `relogin` 断线重连**：支持基于 HMAC-SHA256 签名 `reconnectionTicket` 的校验、过期检查与 `event="relogin"` 会话恢复（保留原 `endpointId` 并签发新票据）。
- **零转码 `MediaRecorder`（`libavformat`）**：原生支持 **MKV / WebM / fragmented MP4** 容器直接复用封装（VP8/VP9/H.264/H.265/AV1 + Opus/PCMU/PCMA），自动从 Annex-B 关键帧提取 SPS/PPS/VPS 写入 MP4 `extradata` 并保持 PTS 单调递增。
- **硬件编码器自动探测与软编回退**：`FFmpegFrameEncoder` 支持通过 `FRAMEDAG_HW_ACCEL=auto|vaapi|nvenc`（或 `setHwAccelMode`）探测 NVENC/VAAPI 编码器，不可用时回退至 LGPL/宽松许可编码器 `libvpx`/`libvpx-vp9`/`libopenh264`/`libkvazaar`/`libaom-av1`/`libsvtav1`。GPL 编码器 `libx264`/`libx265` 默认禁用，仅在显式 `-DFRAMEDAG_ENABLE_GPL_ENCODERS=ON` 或运行时 `FRAMEDAG_ALLOW_GPL_ENCODERS=1` 时启用（见 `THIRD_PARTY_NOTICES.md`）。
- **Sanitizers 与 CI 流水线**：根 `CMakeLists.txt` 提供 `-DFRAMEDAG_ENABLE_SANITIZERS=ON`（宿主 C++20 目标启用 ASan + UBSan，`libframedag_rtc_adapter.so` 保持隔离）；新增 [`.github/workflows/ci.yml`](.github/workflows/ci.yml) 执行 Release 构建、CTest、零 JS 与 ABI 符号检查及 Sanitizers 任务。

## 扩展模块（轻量化重建与解耦微服务）

- **`recording`（[`framedag_recording_agent`](source/agent/recording/)）**：基于 `InternalClient` + `MediaRecorder` 的服务端无转码录制服务，支持单流或 MCU 合流封装为 MKV/MP4/WebM，支持 `MediaHub::AddServerSideMediaSubscription("recording")` 与 REST `/v1/sessions/:session/recordings`。
- **`streaming`（[`framedag_streaming_agent`](source/agent/streaming/)）**：基于 FFmpeg 6 `libavformat` 支持 RTMP/FLV、HLS、MPEG-TS、MKV、fMP4 推流以及 RTSP/RTMP/本地文件拉流（自动 `h264_mp4toannexb` / `hevc_mp4toannexb`）；WHIP/WHEP 端点由 `framedag-edge` 的 Portal 提供。
- **`cascading`（[`CascadeBridge`](source/agent/media_hub/CascadeBridge.h)）**：在 `media_hub` 中提供跨集群 `InternalServer`/`InternalClient`（支持 TLS）流级联中继与 `GetMediaStreamInternalAddress`/`StartCascade`/`StopCascade`/`GetCascades` RPC 及 REST `/v1/sessions/:session/cascades`。
- **`sip`（解耦外部网关 [`framedag_sip_gateway`](source/agent/sip/)）**：纯 C++20 轻量化 RFC 3261 UDP SIP + RFC 3550/6184 RTP 网关（零 `libre` 依赖），支持 `REGISTER`/`OPTIONS`/`INVITE`/`ACK`/`BYE`、呼入/呼出双向媒体桥接与 `InternalServer` 接入。

## 构建与测试（Ubuntu 24.04）

```bash
# 1. 拉取 WebRTC M161 及匹配的 Clang / libc++
./scripts/fetch_webrtc.sh

# 2. CMake + Ninja 构建
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# 3. 运行全部单元测试与端到端集成测试
# 若本机 FFmpeg 为 GPL 构建（如 Ubuntu libavcodec，仅提供 libx264），本地测试需显式允许；
# 生产/二进制分发请改用 scripts/build_ffmpeg_lgpl.sh 构建的 LGPL-only FFmpeg。
FRAMEDAG_ALLOW_GPL_ENCODERS=1 ctest --test-dir build --output-on-failure --verbose --timeout 45
```

## 运行

### 明文开发模式

先启动媒体核心，再在 `framedag-edge` 仓库启动 Portal + Management API：

```bash
./scripts/start_framedag.sh start
(cd ../framedag-edge && ./scripts/start_edge.sh start)
# 访问浏览器 Demo / Management Console: http://127.0.0.1:3000/
./scripts/start_framedag.sh status
./scripts/start_framedag.sh stop
(cd ../framedag-edge && ./scripts/start_edge.sh stop)
```

### HTTPS / WSS + TURN 模式

```bash
# 1. 生成自签名开发证书 (SAN: localhost, 127.0.0.1)
./scripts/gen_dev_certs.sh certs

# 2. 媒体核心启用 STUN/TURN 启动
FRAMEDAG_STUN_SERVER="stun.example.com" FRAMEDAG_STUN_PORT="3478" \
FRAMEDAG_TURN_SERVER="turn.example.com" FRAMEDAG_TURN_PORT="3478" \
FRAMEDAG_TURN_USER="user" FRAMEDAG_TURN_PASS="pass" FRAMEDAG_TURN_TRANSPORT="udp" \
./scripts/start_framedag.sh start

# 3. 在 framedag-edge 中以 TLS 启动 Management API / Portal
(cd ../framedag-edge && FRAMEDAG_TLS_CERT="$PWD/../framedag/certs/cert.pem" \
  FRAMEDAG_TLS_KEY="$PWD/../framedag/certs/key.pem" ./scripts/start_edge.sh start)
```

Docker 多阶段构建与 systemd 单元分别位于 `docker/Dockerfile` 与 `deploy/systemd/framedag.service`。

## 来源与致谢

FrameDAG 媒体核心基于 [Open WebRTC Toolkit (OWT Server)](https://github.com/open-webrtc-toolkit/owt-server)（Copyright (C) Intel Corporation 及 OWT-Server 贡献者，Apache-2.0）进行开发，并保留了上游 git 历史。主要修改包括：C++20 重构与模块合并、移除 Node.js/legacy WebRTC、升级至 WebRTC M161 与 FFmpeg 6、品牌与接口重命名（OWT-Server → FrameDAG），以及新增 recording/streaming/SIP/MediaHub 等能力。上游归属、文件级版权声明与修改说明见 [`NOTICE`](NOTICE) 与 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。

## 许可证

Apache-2.0（见 [`LICENSE`](LICENSE)、[`NOTICE`](NOTICE)）。

- 第三方组件及其许可证汇总：见 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)；WebRTC M161 完整 NOTICE 见 [`third_party/notices/webrtc-m161-NOTICE.txt`](third_party/notices/webrtc-m161-NOTICE.txt)。
- **FFmpeg 构建要求**：本仓库动态链接系统 FFmpeg。二进制/Docker 分发请使用 **LGPL-only** 构建的 FFmpeg（`--disable-gpl --disable-nonfree`，不启用 libx264/libx265 等 GPL 组件），否则可能触发 GPL 分发义务；可使用 `scripts/build_ffmpeg_lgpl.sh` 构建并校验 LGPL-only 版本，详见 `THIRD_PARTY_NOTICES.md`。

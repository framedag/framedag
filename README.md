# OWT-Server (Pure C++20 & WebRTC M161)

纯 **C++20** 重构版本的 Open WebRTC Toolkit Server（彻底移除 Node.js、`node-gyp`、RabbitMQ 与 legacy WebRTC M59/M88，统一升级至 **Shiguredo WebRTC M161** 并通过 ABI 隔离动态库 `libowt_rtc_adapter.so` 集成）。

详细架构设计与五阶段重构记录请参阅 [`doc/cpp20_architecture_refactor.md`](doc/cpp20_architecture_refactor.md)。

## 核心服务（7 个独立 C++20 二进制）

| 服务 | 默认端口 | 协议 | 目录 |
| --- | --- | --- | --- |
| `owt_cluster_manager` | `10080` | gRPC | `source/cluster_manager/cpp/` |
| `owt_webrtc_agent` | `50051` | gRPC + ICE/DTLS/SRTP | `source/agent/webrtc/cpp/` |
| `owt_audio_agent` | `50052` | gRPC + Internal TCP | `source/agent/audio/cpp/` |
| `owt_video_agent` | `50053` | gRPC + Internal TCP | `source/agent/video/cpp/` |
| `owt_conference_agent` | `50054` | gRPC | `source/agent/conference/cpp/` |
| `owt_management_api` | `3000` | HTTP/1.1 REST (MAuth + SQLite 3) | `source/management_api/cpp/` |
| `owt_portal` | `8080` | RFC 6455 WebSocket (JSON) | `source/portal/cpp/` |

## 构建与测试（Ubuntu 24.04）

```bash
# 1. 拉取 WebRTC M161 及匹配的 Clang / libc++
./scripts/fetch_webrtc.sh

# 2. CMake + Ninja 构建
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# 3. 运行全部 18 套单元测试与端到端集成测试
ctest --test-dir build --output-on-failure --verbose
```

## 运行

```bash
./scripts/start_owt_cpp.sh start
./scripts/start_owt_cpp.sh status
./scripts/start_owt_cpp.sh stop
```

Docker 多阶段构建与 systemd 单元分别位于 `docker/Dockerfile` 与 `deploy/systemd/owt-server.service`。

## 许可证

Apache-2.0（见 [`LICENSE`](LICENSE)）。

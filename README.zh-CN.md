<p align="center">
  <img src="brand/framedag-mark.svg" alt="FrameDAG" width="76" height="76" />
</p>

<h1 align="center">FrameDAG</h1>

<p align="center">
  <strong>面向实时视频 AI 的自托管 C++20 可视化 DAG 引擎与 Studio</strong><br/>
  <code>/dev/shm</code> 零拷贝 Python 沙箱 · 插件化 C ABI 推理 · 原生 RTSP / ONVIF / GB/T 28181 / WHEP · 浏览器 3D 查看器
</p>

<p align="center">
  <a href="https://github.com/framedag/framedag/actions/workflows/ci.yml"><img src="https://github.com/framedag/framedag/actions/workflows/ci.yml/badge.svg" alt="CI" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache--2.0-10B981.svg" alt="License: Apache-2.0" /></a>
  <a href="CMakeLists.txt"><img src="https://img.shields.io/badge/C%2B%2B-20-blue.svg" alt="C++20" /></a>
  <a href="docker-compose.yml"><img src="https://img.shields.io/badge/Docker-Compose-2496ED.svg?logo=docker&logoColor=white" alt="Docker Compose" /></a>
  <a href="https://github.com/framedag/framedag/discussions"><img src="https://img.shields.io/badge/Community-Discussions-7C3AED.svg" alt="Discussions" /></a>
</p>

<p align="center">
  <a href="README.md">English</a> · <strong>简体中文</strong> · <a href="https://framedag.com">官网</a> · <a href="ROADMAP.md">路线图</a> · <a href="CONTRIBUTING.md">参与贡献</a>
</p>

<p align="center">
  <img src="docs/assets/studio-pipeline.png" alt="FrameDAG Studio — 可视化类型安全 DAG 编排界面" width="100%" />
</p>

---

## 为什么选择 FrameDAG？

在生产环境落地实时视频 AI 时，团队往往被迫二选一：**纯 Python 脚本**容易卡在 GIL 与帧拷贝序列化瓶颈；而 **GStreamer / DeepStream** 虽然性能高，却往往绑定单一硬件厂商、调试成本高，且缺少可视化编排与数据闭环。

FrameDAG 用一套 Apache-2.0 自托管平台同时解决两边痛点：

- **纯 C++20 执行核 + 零拷贝 Python 沙箱**：多路视频流接入、图像节点图、追踪与规则判定运行在 C++20；任意 Python AI 算法运行在独立子进程沙箱中，通过 POSIX `/dev/shm` + UDS 零拷贝交换 1080p 帧，并支持超时熔断与 `SIGKILL` 自动拉起恢复。
- **零框架/零厂商绑定**：平台核心不硬连 ONNX Runtime、OpenVINO、TensorRT 或 LibTorch，所有推理与训练后端均通过稳定 C ABI（[`sdk/cpp`](sdk/cpp)）或 Python SDK（[`sdk/python`](sdk/python)）以 `framedag.pack.v1` 声明式扩展包接入（见 [`framedag-packs`](https://github.com/framedag/framedag-packs)）。
- **原生工业与安防相机协议栈**：内置 RTSP/RTMP/HLS/SRT/V4L2 拉流、无 `libwebrtc` 重依赖的原生 C++20 **WHEP**、**ONVIF** WS-Discovery/SOAP/PTZ、**海康 SADP/ISAPI**、**大华 DHIP** 及内置 **GB/T 28181** SIP + RTP/MPEG-PS 服务端，所有设备凭据经 AES-256-GCM 静态加密存储。
- **一体化 Studio 研发与运维闭环**：React Flow 类型化节点编排、单帧步进调试、监控页在线画 ROI 不断流热更新、Event v1 统一事件与 HMAC Webhook、难例数据回流（一键导出 YOLO/COCO ZIP）、模型训练工作流，以及内置 Three.js 浏览器 3D 点云 / GLB / 镜头轨迹查看器。

### 与主流方案定位对比

| 能力 | **FrameDAG** | NVIDIA DeepStream | GStreamer | Frigate | ComfyUI |
| --- | :---: | :---: | :---: | :---: | :---: |
| 高性能 C++20 实时 DAG 引擎 | ✅ | C / GStreamer | C | Python + FFmpeg | Python |
| `/dev/shm` 零拷贝隔离 Python 沙箱 | ✅ | ❌ | ❌ | ❌ | 同进程 |
| 跨硬件多后端（ORT / OpenVINO / TRT / LibTorch） | ✅ 插件化 | 仅 NVIDIA | 插件 | 有限 | PyTorch |
| 可视化类型化节点编辑器 + 单帧步进调试 | ✅ Web Studio | ❌ | ❌ | ❌ | ✅（离线生成） |
| 原生 ONVIF / GB/T 28181 / SADP / ISAPI / WHEP | ✅ 内置 | ❌ | 部分 | RTSP / ONVIF | ❌ |
| 策略门控、Event v1、难例闭环与 3D 查看器 | ✅ 内置 | ❌ | ❌ | 仅告警 | ❌ |
| 开源协议 | **Apache-2.0** | 专有 SDK | LGPL | MIT | GPL-3.0 |

---

## 60 秒快速体验（Docker Compose）

无需本地安装 GCC 14 或 Node.js，一条命令启动完整平台（内置 49 个核心算子、512MB `/dev/shm` Python 沙箱、LGPL-only FFmpeg 与 **FrameDAG Studio**）：

```bash
git clone https://github.com/framedag/framedag.git
cd framedag
docker compose up -d
```

打开浏览器访问 **<http://localhost:3000>**（界面支持左下角一键切换 **English / 简体中文**）：

- **默认演示账号**：`admin` / `framedag-demo-admin`（可通过 `FRAMEDAG_ADMIN_USER`、`FRAMEDAG_ADMIN_PASSWORD` 覆盖）
- **停止并清理**：`docker compose down`（加 `-v` 同步清理持久化数据卷）

---

## 10 行代码写一个零拷贝 Python 算子

基于 [`framedag_sdk`](sdk/python) 编写单文件算子即可通过 Studio 或 `python.custom_op` 直接加载，图像帧通过 POSIX `/dev/shm` 以零拷贝 NumPy 视图传入：

```python
from framedag_sdk import FrameView, operator, with_image, emit_event

@operator("defect_highlight")
def defect_highlight(frame: FrameView, config: dict):
    img = frame.array  # 基于 /dev/shm 的零拷贝 NumPy 视图 (BGR8)
    annotations = dict(frame.annotations)
    annotations["judgement"] = {"passed": True, "score": 0.98}
    emit_event(annotations, event_type="inspection.passed", category="quality", severity="info")
    return with_image(annotations, img, "BGR8")
```

追求极致原生性能时，可基于 [`sdk/cpp/include/framedag_sdk/framedag_operator.h`](sdk/cpp/include/framedag_sdk/framedag_operator.h) 的稳定 C ABI 构建独立 `.so` 插件——完整指南见 [`docs/PLUGIN_SDK.md`](docs/PLUGIN_SDK.md)，生产级参考实现见 [`framedag-packs`](https://github.com/framedag/framedag-packs)。

---

## 系统架构

```mermaid
flowchart LR
  subgraph Ingest["多协议设备发现与流接入"]
    CAM["RTSP / RTMP / HLS / SRT / V4L2"]
    PROTO["ONVIF · GB/T 28181 · SADP/ISAPI · DHIP"]
    WHEP["原生 WHEP · FrameDAG Media（可选）"]
  end

  subgraph Worker["C++20 引擎执行节点"]
    HUB["MediaStreamHub<br/>（1-to-N 零拷贝扇出 + 预录缓冲）"]
    DAG["类型化 DAG 执行器<br/>（实时低延迟 / 严格确定性双模式）"]
    CABI["C ABI 原生插件<br/>（OpenCV · ByteTrack · ORT / OV / TRT / LibTorch）"]
    PY["Python SHM 沙箱<br/>（POSIX /dev/shm + UDS · 崩溃自动拉起）"]
  end

  subgraph Control["控制面与 FrameDAG Studio"]
    CP["Boost.Beast HTTP/WS + gRPC + SQLite WAL<br/>Ed25519 JWT · AES-256-GCM 金库 · PolicyEngine"]
    EVT["Event v1 · WS 实时推送 · HMAC Webhook<br/>难例闭环（YOLO/COCO 一键导出）"]
    UI["FrameDAG Studio<br/>（React 19 · React Flow · Three.js 3D 查看器）"]
  end

  Ingest --> HUB --> DAG
  DAG <--> CABI
  DAG <--> PY
  DAG --> CP
  CP --> EVT
  CP <--> UI
```

---

## Studio 界面一览

<table>
  <tr>
    <td width="50%">
      <img src="docs/assets/studio-dashboard.png" alt="FrameDAG Studio 平台总览" />
      <p align="center"><sub><strong>平台总览</strong> — 计算节点在线状态、已加载算子、视频流与策略运行态势</sub></p>
    </td>
    <td width="50%">
      <img src="docs/assets/studio-devices.png" alt="FrameDAG Studio 多协议设备管理" />
      <p align="center"><sub><strong>多协议设备管理</strong> — 局域网自动发现与管理 SADP、ONVIF、GB/T 28181、DHIP、mDNS 与 V4L2 设备</sub></p>
    </td>
  </tr>
</table>

---

## 核心能力与详细文档

| 模块 | 核心特性 | 详细文档 |
| --- | --- | --- |
| **类型化图像节点图** | `Frame`/`Mask`/`Transform2D`/标量连接口、缩放/旋转/裁剪标注坐标同步变换、按需求值、单帧逐端口调试 | [`docs/IMAGE_NODE_GRAPH.md`](docs/IMAGE_NODE_GRAPH.md) |
| **插件 SDK（C++ / Python）** | 稳定 C ABI（`framedag_register_operators`、`framedag_benchmark_model`）、`libframedag_sdk.a`、Python `@operator` SDK | [`docs/PLUGIN_SDK.md`](docs/PLUGIN_SDK.md) |
| **多推理后端加速** | 通过 `modelBinding` 声明式接入 ONNX Runtime、Intel OpenVINO、NVIDIA TensorRT、LibTorch | [`docs/INFERENCE_BACKENDS.md`](docs/INFERENCE_BACKENDS.md) |
| **模型训练与研发闭环** | 数据集管理 → 外部/自定义 Python 训练器 → 模型自动注册 → 推理部署与评测反馈 | [`docs/TRAINING_WORKFLOWS.md`](docs/TRAINING_WORKFLOWS.md) · [`docs/CUSTOM_TRAINING_ALGORITHMS.md`](docs/CUSTOM_TRAINING_ALGORITHMS.md) |
| **多流同步与 3D 查看器** | 多路视频流 barrier 同步（`FrameView.inputs`）、Three.js PLY/GLB/相机轨迹查看器、4DGS 与 VGGT 示例 | [`docs/MULTI_STREAM_MULTI_INPUT.md`](docs/MULTI_STREAM_MULTI_INPUT.md) · [`docs/3D_VIEWER.md`](docs/3D_VIEWER.md) |
| **统一事件与策略引擎** | Event v1 结构化事件、7×24 跨零点时间窗、运动侦测/PLC/级联触发、Dry-Run 仿真、HMAC Webhook、YOLO/COCO 导出 | [`docs/EVENTS.md`](docs/EVENTS.md) |
| **媒体资产与 WebRTC 对接** | HLS 分段录制、事件联动自动剪辑、可选运行时对接 FrameDAG Media | [`docs/MEDIA_ASSET_VOD_DESIGN.md`](docs/MEDIA_ASSET_VOD_DESIGN.md) · [`docs/FRAMEDAG_RUNTIME_INTEGRATION.md`](docs/FRAMEDAG_RUNTIME_INTEGRATION.md) |

---

## FrameDAG 生态（3 仓清晰架构）

| 仓库 | 定位与职责 |
| --- | --- |
| [**`framedag/framedag`**](https://github.com/framedag/framedag) *（本仓库）* | 旗舰 C++20 视觉 DAG 编排平台、零拷贝 Python 沙箱、多协议设备/流管理与 FrameDAG Studio |
| [**`framedag/framedag-packs`**](https://github.com/framedag/framedag-packs) | 官方与社区算子扩展包（ONNX Runtime、OpenVINO、TensorRT、LibTorch 训练器、SAM、VGGT、4DGS） |
| [**`framedag/framedag-media`**](https://github.com/framedag/framedag-media) | 可选伴生纯 C++20 WebRTC M161 媒体服务器（SFU/MCU、录制、推拉流、级联、SIP 及仓内 Edge Portal/API/Console） |

---

## 从源码构建与测试（Ubuntu 24.04）

需要支持 C++20 `<format>` 的编译器（**GCC >= 13**，已验证 GCC 13.3 / 14.3）：

```bash
# 1. 安装系统依赖
./scripts/setup_deps.sh

# 2. 编译（C++20 + Ninja）
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# 3. 运行全部 11 套核心 CTest（认证、DAG、类型化图像图、SHM 沙箱、WHEP、ONVIF/ISAPI、GB28181、控制面集成）
# 本机 Ubuntu FFmpeg 为 GPL 构建，测试需显式放行；生产/容器分发请使用 scripts/build_ffmpeg_lgpl.sh。
FRAMEDAG_ALLOW_GPL_ENCODERS=1 ctest --test-dir build --output-on-failure --verbose --timeout 60

# 4. 启动服务与 Studio 开发服务器
./scripts/start_framedag.sh
# 另开终端：
cd studio && npm ci && npm run dev
```

<details>
<summary><strong>环境变量与 GB/T 28181 启动参数</strong></summary>

| 变量 | 说明 | 默认值 |
| --- | --- | --- |
| `FRAMEDAG_ADMIN_USER` | 初始管理员用户名 | `admin` |
| `FRAMEDAG_ADMIN_PASSWORD` | 初始管理员密码（`start_framedag.sh` 未设置时自动生成并打印） | — |
| `FRAMEDAG_DATA_DIR` | SQLite DB、密钥、模型、快照与难例目录 | `./framedag_data` |
| `FRAMEDAG_CREDENTIAL_KEY` | 可选 `CredentialVault` AES-256-GCM 主密钥 | 自动生成 |
| `FRAMEDAG_OIDC_ISSUER` / `FRAMEDAG_OIDC_CLIENT_ID` | 可选 OIDC 认证配置 | — |

GB/T 28181 SIP 默认关闭，需显式 `--gb28181-enable --gb28181-password <密码>`（或设置 `FRAMEDAG_GB28181_PASSWORD`）。

</details>

---

## 参与贡献与社区

非常欢迎各种形式的贡献！最轻松的首次贡献方式是在 [**`framedag-packs`**](https://github.com/framedag/framedag-packs) 中贡献一个单文件 Python `@operator` 扩展包（如 YOLO11、PaddleOCR、Depth Anything V2、SAM 2、Whisper 等，欢迎认领 [`good first issue`](https://github.com/framedag/framedag-packs/labels/good%20first%20issue)）。

- 阅读 [`CONTRIBUTING.md`](CONTRIBUTING.md) 与 [`ROADMAP.md`](ROADMAP.md)
- 在 [GitHub Discussions](https://github.com/framedag/framedag/discussions) 提问交流与分享案例
- 安全漏洞请按 [`SECURITY.md`](SECURITY.md) 私下反馈

---

## 许可证与合规

采用 **Apache-2.0** 协议（见 [`LICENSE`](LICENSE)、[`NOTICE`](NOTICE) 与 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)）。

- **分发使用 LGPL-only FFmpeg**：官方 [`docker/Dockerfile`](docker/Dockerfile) 通过 [`scripts/build_ffmpeg_lgpl.sh`](scripts/build_ffmpeg_lgpl.sh) 构建 `--disable-gpl --disable-nonfree` 版本并自动校验不含 GPL 编码器（`libx264`/`libx265`）。
- **自动化合规门禁**：CI 强制执行 REUSE/SPDX 检查、CycloneDX SBOM 生成（Syft + npm）与 `scripts/license_policy.py` 策略审查。
- **非商业模型权重严格隔离**：VGGT-1B（CC-BY-NC-4.0）等研究示例独立维护在 [`framedag-packs`](https://github.com/framedag/framedag-packs) 并受显式环境变量门控，绝不随本核心仓库分发。

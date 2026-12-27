<p align="center">
  <img src="brand/framedag-mark.svg" alt="FrameDAG" width="76" height="76" />
</p>

<h1 align="center">FrameDAG</h1>

<p align="center">
  <strong>Self-hosted C++20 visual DAG engine &amp; Studio for real-time video AI</strong><br/>
  Zero-copy <code>/dev/shm</code> Python sandbox · Pluggable C ABI inference · Native RTSP / ONVIF / GB/T 28181 / WHEP · Browser 3D Viewer
</p>

<p align="center">
  <a href="https://github.com/framedag/framedag/actions/workflows/ci.yml"><img src="https://github.com/framedag/framedag/actions/workflows/ci.yml/badge.svg" alt="CI" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache--2.0-10B981.svg" alt="License: Apache-2.0" /></a>
  <a href="CMakeLists.txt"><img src="https://img.shields.io/badge/C%2B%2B-20-blue.svg" alt="C++20" /></a>
  <a href="docker-compose.yml"><img src="https://img.shields.io/badge/Docker-Compose-2496ED.svg?logo=docker&logoColor=white" alt="Docker Compose" /></a>
  <a href="https://github.com/framedag/framedag/discussions"><img src="https://img.shields.io/badge/Community-Discussions-7C3AED.svg" alt="Discussions" /></a>
</p>

<p align="center">
  <strong>English</strong> · <a href="README.zh-CN.md">简体中文</a> · <a href="https://framedag.com">Website</a> · <a href="ROADMAP.md">Roadmap</a> · <a href="CONTRIBUTING.md">Contributing</a>
</p>

<p align="center">
  <img src="docs/assets/studio-pipeline.png" alt="FrameDAG Studio — Visual Typed DAG Pipeline Editor" width="100%" />
</p>

---

## Why FrameDAG?

Building production real-time video AI pipelines usually forces an ugly trade-off: **Python prototypes** hit GIL and serialization walls, while **C++/GStreamer/DeepStream pipelines** lock you to a single GPU vendor, require heavy boilerplate, and lack a visual debugging or operations loop.

FrameDAG bridges both worlds in a single Apache-2.0, self-hosted platform:

- **C++20 Core + Zero-Copy Python Sandbox** — Run high-throughput ingest, tracking, and typed image graphs in pure C++20 while executing any Python AI model inside an isolated subprocess over POSIX `/dev/shm` + Unix domain sockets (with timeout circuit breakers and automatic `SIGKILL` recovery).
- **Zero Vendor or Framework Lock-in** — Core never links ONNX Runtime, OpenVINO, TensorRT, or LibTorch. All inference & training backends plug in through a stable C ABI ([`sdk/cpp`](sdk/cpp)) or Python SDK ([`sdk/python`](sdk/python)) and declarative `framedag.pack.v1` manifests in [`framedag-packs`](https://github.com/framedag/framedag-packs).
- **Industrial & Surveillance Native** — Built-in RTSP/RTMP/HLS/SRT/V4L2 ingest, native C++20 **WHEP** (without `libwebrtc` bloat), **ONVIF** WS-Discovery/SOAP/PTZ, **Hikvision SADP/ISAPI**, **Dahua DHIP**, and native **GB/T 28181** SIP + RTP/MPEG-PS server, backed by an AES-256-GCM credential vault.
- **Full Closed Loop in One Studio** — Visual React Flow DAG orchestration, single-frame step debugging, live hot-reloaded ROI polygons, Event v1 + HMAC webhooks, hard-example curation (YOLO/COCO ZIP export), model training workflows, and an in-browser Three.js 3D point-cloud / GLB / camera-pose viewer.

### How FrameDAG Compares

| Capability | **FrameDAG** | NVIDIA DeepStream | GStreamer | Frigate | ComfyUI |
| --- | :---: | :---: | :---: | :---: | :---: |
| Pure C++20 real-time DAG core | ✅ | C / GStreamer | C | Python + FFmpeg | Python |
| Zero-copy `/dev/shm` Python operator sandbox | ✅ | ❌ | ❌ | ❌ | In-process |
| Cross-vendor backends (ORT / OpenVINO / TRT / LibTorch) | ✅ Pluggable | NVIDIA only | Plugins | Limited | PyTorch |
| Visual typed node editor + single-frame step debug | ✅ Web Studio | ❌ | ❌ | ❌ | ✅ (Offline gen) |
| Native ONVIF / GB/T 28181 / SADP / ISAPI / WHEP | ✅ Built-in | ❌ | Partial | RTSP / ONVIF | ❌ |
| Policy gating, Event v1, hard-example loop & 3D Viewer | ✅ Built-in | ❌ | ❌ | Alerts only | ❌ |
| License | **Apache-2.0** | Proprietary SDK | LGPL | MIT | GPL-3.0 |

---

## 60-Second Quickstart (Docker Compose)

Launch the full C++20 Control Plane, Engine Worker (49 built-in operators + 512MB `/dev/shm` Python sandbox + LGPL-only FFmpeg), and **FrameDAG Studio** with one command:

```bash
git clone https://github.com/framedag/framedag.git
cd framedag
docker compose up -d
```

Open **<http://localhost:3000>** in your browser:

- **Default demo credentials**: `admin` / `framedag-demo-admin` *(override with `FRAMEDAG_ADMIN_USER` and `FRAMEDAG_ADMIN_PASSWORD`)*
- **Stop & clean up**: `docker compose down` *(add `-v` to remove persisted volume)*

---

## Write a Zero-Copy Python Operator in 10 Lines

Drop a single Python file using [`framedag_sdk`](sdk/python) and load it directly in Studio or via `python.custom_op` — frames arrive as zero-copy NumPy views over POSIX `/dev/shm`:

```python
from framedag_sdk import FrameView, operator, with_image, emit_event

@operator("defect_highlight")
def defect_highlight(frame: FrameView, config: dict):
    img = frame.array  # Zero-copy NumPy view over /dev/shm (BGR8)
    annotations = dict(frame.annotations)
    annotations["judgement"] = {"passed": True, "score": 0.98}
    emit_event(annotations, event_type="inspection.passed", category="quality", severity="info")
    return with_image(annotations, img, "BGR8")
```

Need maximum native throughput? Implement a standalone `.so` plugin against the stable C ABI in [`sdk/cpp/include/framedag_sdk/framedag_operator.h`](sdk/cpp/include/framedag_sdk/framedag_operator.h) — see [`docs/PLUGIN_SDK.md`](docs/PLUGIN_SDK.md) and production reference plugins in [`framedag-packs`](https://github.com/framedag/framedag-packs).

---

## Architecture

```mermaid
flowchart LR
  subgraph Ingest["Multi-Protocol Ingest & Discovery"]
    CAM["RTSP / RTMP / HLS / SRT / V4L2"]
    PROTO["ONVIF · GB/T 28181 · SADP/ISAPI · DHIP"]
    WHEP["Native WHEP · FrameDAG Media (Optional)"]
  end

  subgraph Worker["C++20 Engine Worker"]
    HUB["MediaStreamHub<br/>(1-to-N Zero-Copy Fan-Out + Pre-Roll)"]
    DAG["Typed DAG Executor<br/>(Realtime / Strict Deterministic)"]
    CABI["C ABI Native Plugins<br/>(OpenCV · ByteTrack · ORT / OV / TRT / LibTorch)"]
    PY["Python SHM Sandbox<br/>(POSIX /dev/shm + UDS · Auto-Recovery)"]
  end

  subgraph Control["Control Plane & FrameDAG Studio"]
    CP["Boost.Beast HTTP/WS + gRPC + SQLite WAL<br/>Ed25519 JWT · AES-256-GCM Vault · PolicyEngine"]
    EVT["Event v1 · WS Live Stream · HMAC Webhooks<br/>Hard-Example Loop (YOLO/COCO Export)"]
    UI["FrameDAG Studio<br/>(React 19 · React Flow · Three.js 3D Viewer)"]
  end

  Ingest --> HUB --> DAG
  DAG <--> CABI
  DAG <--> PY
  DAG --> CP
  CP --> EVT
  CP <--> UI
```

---

## Studio Preview

<table>
  <tr>
    <td width="50%">
      <img src="docs/assets/studio-dashboard.png" alt="FrameDAG Studio Overview Dashboard" />
      <p align="center"><sub><strong>Platform Overview</strong> — Live worker nodes, loaded operators, streams, and policy status</sub></p>
    </td>
    <td width="50%">
      <img src="docs/assets/studio-devices.png" alt="FrameDAG Studio Multi-Protocol Device Management" />
      <p align="center"><sub><strong>Device Management</strong> — LAN discovery &amp; management for SADP, ONVIF, GB/T 28181, DHIP, mDNS, and V4L2</sub></p>
    </td>
  </tr>
</table>

---

## Core Capabilities & Deep-Dive Docs

| Area | Highlights | Documentation |
| --- | --- | --- |
| **Typed Image Node Graph** | `Frame`/`Mask`/`Transform2D`/scalar sockets, synchronized bbox/keypoint transforms, demand-driven evaluation, single-frame per-port debug | [`docs/IMAGE_NODE_GRAPH.md`](docs/IMAGE_NODE_GRAPH.md) |
| **Plugin SDK (C++ & Python)** | Stable C ABI (`framedag_register_operators`, `framedag_benchmark_model`), `libframedag_sdk.a`, Python `@operator` SDK | [`docs/PLUGIN_SDK.md`](docs/PLUGIN_SDK.md) |
| **Multi-Backend Inference** | Pluggable ONNX Runtime, Intel OpenVINO, NVIDIA TensorRT, LibTorch via declarative `modelBinding` manifests | [`docs/INFERENCE_BACKENDS.md`](docs/INFERENCE_BACKENDS.md) |
| **Training & Algorithm Loop** | Datasets → external / custom Python trainers → model registry → deployment & evaluation feedback | [`docs/TRAINING_WORKFLOWS.md`](docs/TRAINING_WORKFLOWS.md) · [`docs/CUSTOM_TRAINING_ALGORITHMS.md`](docs/CUSTOM_TRAINING_ALGORITHMS.md) |
| **Multi-Stream Sync & 3D Viewer** | Barrier-synchronized multi-view inputs (`FrameView.inputs`), Three.js PLY/GLB/camera-frustum viewer, 4DGS & VGGT packs | [`docs/MULTI_STREAM_MULTI_INPUT.md`](docs/MULTI_STREAM_MULTI_INPUT.md) · [`docs/3D_VIEWER.md`](docs/3D_VIEWER.md) |
| **Unified Events & Policy Engine** | Event v1 envelope, 7×24 time windows, motion/PLC/cascade triggers, dry-run simulator, HMAC webhooks, YOLO/COCO export | [`docs/EVENTS.md`](docs/EVENTS.md) |
| **Media Assets & WebRTC Bridge** | HLS recording, event-triggered auto-clipping, optional runtime bridge to FrameDAG Media | [`docs/MEDIA_ASSET_VOD_DESIGN.md`](docs/MEDIA_ASSET_VOD_DESIGN.md) · [`docs/FRAMEDAG_RUNTIME_INTEGRATION.md`](docs/FRAMEDAG_RUNTIME_INTEGRATION.md) |

---

## FrameDAG Ecosystem

FrameDAG is organized into **3 self-contained repositories**:

| Repository | Role |
| --- | --- |
| [**`framedag/framedag`**](https://github.com/framedag/framedag) *(this repo)* | Flagship C++20 visual DAG engine, zero-copy Python sandbox, device/stream ingest, control plane & FrameDAG Studio |
| [**`framedag/framedag-packs`**](https://github.com/framedag/framedag-packs) | Official & community operator packs (ONNX Runtime, OpenVINO, TensorRT, LibTorch trainer, SAM, VGGT, 4DGS) |
| [**`framedag/framedag-media`**](https://github.com/framedag/framedag-media) | Optional companion pure C++20 WebRTC M161 media server (SFU/MCU, recording, streaming, SIP, in-tree Edge Portal/API/Console) |

---

## Build from Source & Test (Ubuntu 24.04)

Requires a C++20 compiler with `<format>` support (**GCC >= 13**, validated on GCC 13.3 / 14.3):

```bash
# 1. Install system dependencies
./scripts/setup_deps.sh

# 2. Configure and build (C++20 + Ninja)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# 3. Run all 11 core CTest suites (auth, DAG, typed image graph, SHM sandbox, WHEP, ONVIF/ISAPI, GB28181, control plane)
# Local Ubuntu FFmpeg is GPL-built; production/container builds use scripts/build_ffmpeg_lgpl.sh.
FRAMEDAG_ALLOW_GPL_ENCODERS=1 ctest --test-dir build --output-on-failure --verbose --timeout 60

# 4. Run services + Studio dev server
./scripts/start_framedag.sh
# In another terminal:
cd studio && npm ci && npm run dev
```

<details>
<summary><strong>Environment variables &amp; GB/T 28181 flags</strong></summary>

| Variable | Description | Default |
| --- | --- | --- |
| `FRAMEDAG_ADMIN_USER` | Initial admin username | `admin` |
| `FRAMEDAG_ADMIN_PASSWORD` | Initial admin password (auto-generated by `start_framedag.sh` if unset) | — |
| `FRAMEDAG_DATA_DIR` | SQLite DB, keys, models, snapshots & hard examples directory | `./framedag_data` |
| `FRAMEDAG_CREDENTIAL_KEY` | Optional AES-256-GCM master key for `CredentialVault` | auto-generated |
| `FRAMEDAG_OIDC_ISSUER` / `FRAMEDAG_OIDC_CLIENT_ID` | Optional OIDC authentication settings | — |

GB/T 28181 SIP is disabled by default; enable with `--gb28181-enable --gb28181-password <secret>` (or `FRAMEDAG_GB28181_PASSWORD`).

</details>

---

## Contributing & Community

We welcome contributions of all sizes! The fastest way to make your first contribution is building a new single-file Python `@operator` pack in [**`framedag-packs`**](https://github.com/framedag/framedag-packs) (YOLO11, PaddleOCR, Depth Anything V2, SAM 2, Whisper, and more — check [`good first issue`](https://github.com/framedag/framedag-packs/labels/good%20first%20issue)).

- Read [`CONTRIBUTING.md`](CONTRIBUTING.md) and [`ROADMAP.md`](ROADMAP.md)
- Join [GitHub Discussions](https://github.com/framedag/framedag/discussions) for architecture & usage Q&A
- Report security issues privately per [`SECURITY.md`](SECURITY.md)

---

## License & Compliance

Licensed under **Apache-2.0** (see [`LICENSE`](LICENSE), [`NOTICE`](NOTICE), and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)).

- **LGPL-only FFmpeg for distribution**: The official [`docker/Dockerfile`](docker/Dockerfile) builds FFmpeg via [`scripts/build_ffmpeg_lgpl.sh`](scripts/build_ffmpeg_lgpl.sh) (`--disable-gpl --disable-nonfree`) and verifies absence of GPL encoders (`libx264`/`libx265`).
- **Automated license hygiene**: CI enforces REUSE/SPDX linting, CycloneDX SBOM generation (Syft + npm), and `scripts/license_policy.py`.
- **Non-commercial model weights are never bundled**: Research packs (such as VGGT-1B under CC-BY-NC-4.0) live separately in [`framedag-packs`](https://github.com/framedag/framedag-packs) behind explicit opt-in gates.

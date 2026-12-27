# FrameDAG Roadmap

This roadmap tracks major milestones across the 3-repository FrameDAG ecosystem ([`framedag`](https://github.com/framedag/framedag), [`framedag-packs`](https://github.com/framedag/framedag-packs), [`framedag-media`](https://github.com/framedag/framedag-media)). Priorities evolve with community feedback — open a thread in [Discussions](https://github.com/framedag/framedag/discussions) to propose or upvote items.

## v0.1.0 — Public Launch & Zero-Friction Onboarding

- [x] Consolidate 5 repositories into 3 self-contained repos (`framedag`, `framedag-packs`, `framedag-media`)
- [x] All-green CI across Release, Sanitizers (ASan+UBSan), Studio build, and REUSE/SBOM policy checks
- [x] One-command `docker compose up -d` demo stack with LGPL-only FFmpeg & 512MB `/dev/shm` sandbox
- [x] Bilingual landing-page READMEs (`README.md` + `README.zh-CN.md`) with Studio screenshots
- [ ] Reproducible `/dev/shm` Python sandbox IPC latency & throughput benchmark suite
- [ ] Automated GitHub Actions release pipeline publishing multi-arch Docker images to GHCR (`ghcr.io/framedag/...`)
- [ ] Publish `framedag-sdk` Python package to PyPI (`pip install framedag-sdk`)
- [ ] Tagged `v0.1.0` release notes across all 3 repos

## v0.2.0 — Ecosystem Growth & Multi-Worker Orchestration

- [ ] Community pack expansion in `framedag-packs`: YOLO11, PaddleOCR, Depth Anything V2, SAM 2, Whisper (`AudioView`)
- [ ] Pre-loaded interactive demo pipeline & sample 3D reconstruction artifact on first Docker launch
- [ ] Multi-worker capability-based scheduling (GPU/NPU/CUDA affinity, worker pools, failover)
- [ ] Multi-file pack registry API (`/v1/packs`) with checksum-verified worker materialization
- [ ] Structured Prometheus / Grafana dashboard templates & OpenTelemetry trace export

## v0.3.0 — GPU Zero-Copy & Enterprise Scale

- [ ] First-class `FRAMEDAG_MEM_CUDA_DEVICE` and `FRAMEDAG_MEM_DMA_BUF` zero-copy frame transport
- [ ] PostgreSQL storage backend option alongside SQLite WAL for HA control plane
- [ ] Role-based access control (RBAC) & workspace/project isolation
- [ ] Signed Helm chart & Kubernetes operator recipes

# Contributing to FrameDAG

Thank you for helping improve FrameDAG! We welcome bug reports, documentation improvements, new operator packs, Studio polish, and C++20 engine enhancements.

## Fastest Way to Contribute

If this is your first PR, consider adding a single-file Python `@operator` pack in [**`framedag-packs`**](https://github.com/framedag/framedag-packs) — no C++ compiler required! Browse [`good first issue`](https://github.com/framedag/framedag-packs/labels/good%20first%20issue) for curated starter packs (YOLO11, PaddleOCR, Depth Anything V2, SAM 2, Whisper).

For core platform ideas and starter tasks, check [`framedag` good first issues](https://github.com/framedag/framedag/labels/good%20first%20issue) and [GitHub Discussions](https://github.com/framedag/framedag/discussions).

## Development Setup (Ubuntu 24.04)

Requires GCC >= 13 (C++20 `<format>`) and Node.js 22 for Studio.

```bash
git clone https://github.com/framedag/framedag.git
cd framedag

# 1. Install build dependencies
./scripts/setup_deps.sh

# 2. Build C++20 engine, control plane, and built-in plugins
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# 3. Run CTest (11 core suites)
FRAMEDAG_ALLOW_GPL_ENCODERS=1 ctest --test-dir build --output-on-failure --timeout 60

# 4. Run Studio frontend dev server
cd studio && npm ci && npm run build
```

You can also run the full stack via `docker compose up -d` (see [`README.md`](README.md)).

## Engineering & Compliance Rules

- **Clean plugin boundary**: Do not link ONNX Runtime, OpenVINO, TensorRT, or LibTorch directly into the platform core. Framework backends belong in [`framedag-packs`](https://github.com/framedag/framedag-packs).
- **No model weights in git**: Never commit `.safetensors`, `.pt`, `.pth`, `.ckpt`, or `.onnx` files.
- **License hygiene (REUSE / SPDX)**:
  - New source files should carry `Copyright (C) 2026 FrameDAG` and `SPDX-License-Identifier: Apache-2.0`.
  - Distribution/Docker builds must remain **LGPL-only FFmpeg** (never enable `--enable-gpl` or `--enable-nonfree` in `docker/Dockerfile` or `scripts/build_ffmpeg_lgpl.sh`).
  - Run `./scripts/package-notices.sh --check` before opening a PR.
- **Formatting & commits**:
  - Use [Conventional Commits](https://www.conventionalcommits.org/) (e.g., `feat(worker): ...`, `fix(studio): ...`, `docs: ...`, `chore(ci): ...`).
  - Keep PRs focused and include tests for behavior changes.

## Pull Request Checklist

1. Branch from `main` using a descriptive name (`feat/...`, `fix/...`, `docs/...`).
2. Verify all relevant CTest suites and `studio` build pass locally.
3. Run `./scripts/package-notices.sh --check` (and `reuse lint` if installed).
4. Ensure GitHub Actions (`build-and-test`, `sanitizers`, `studio-build`, `license-and-sbom`) passes green.

## Code of Conduct

All contributors are expected to follow our [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md).

# FrameDAG Third-Party Notices

This document summarizes third-party software used by FrameDAG and the license
obligations that apply when distributing source or binary artifacts. It is not a
substitute for the full license texts shipped by each upstream project; include
those texts (and the `LICENSE`, `NOTICE`, and `third_party/notices/` files from
this repository) in any distribution or container image.

## Upstream project

- **Open WebRTC Toolkit (OWT Server)** — https://github.com/open-webrtc-toolkit/owt-server
  - Copyright (C) Intel Corporation and OWT-Server contributors
  - License: Apache-2.0 (see `LICENSE`)
  - FrameDAG is a derivative work; see `NOTICE` for modification summary.

## Vendored header-only / source libraries (tracked in `third_party/`)

| Component | Version / source | License | License file |
| --- | --- | --- | --- |
| Asio (standalone) | `third_party/asio` | Boost Software License 1.0 | `third_party/asio/LICENSE_1_0.txt` |
| Crow | `third_party/crow` | BSD-3-Clause | `third_party/crow/LICENSE` |
| IXWebSocket | `third_party/ixwebsocket` | BSD-3-Clause | `third_party/ixwebsocket/LICENSE.txt` |

## Prebuilt WebRTC toolchain (downloaded by `scripts/fetch_webrtc.sh`, not tracked)

- **WebRTC M161** (`m161.8219.0.0`, Shiguredo webrtc-build) — BSD-3-Clause,
  Copyright (c) The WebRTC project authors. Full NOTICE (covering WebRTC,
  BoringSSL, Abseil, libyuv, libvpx, opus, dav1d and other bundled components)
  is tracked at `third_party/notices/webrtc-m161-NOTICE.txt`.
- **Clang / libc++** used by the prebuilt WebRTC toolchain — Apache-2.0 WITH
  LLVM-exception (Clang, see https://llvm.org/LICENSE.txt) and MIT (libc++).
  The libc++ license is tracked at
  `third_party/notices/webrtc-m161-libcxx-LICENSE.TXT`; the downloaded
  toolchain also provides its license files under `third_party/webrtc-m161/`.
- Static linking of `libwebrtc.a` into `libframedag_rtc_adapter.so` still
  requires reproducing the WebRTC NOTICE and applicable third-party notices in
  binary distributions.

## System / dynamically linked libraries (not vendored)

| Component | License | Notes |
| --- | --- | --- |
| gRPC | Apache-2.0 | protobuf (BSD-3-Clause) |
| OpenSSL | Apache-2.0 | OpenSSL 3 |
| spdlog | MIT | |
| nlohmann_json | MIT | |
| OpenCV | Apache-2.0 | |
| SQLite3 | Public Domain | |
| zlib | Zlib | |
| libyuv | BSD-3-Clause | |
| libopus | BSD-3-Clause | |
| libvpx | BSD-3-Clause | |
| libsrtp2 | BSD-3-Clause | |
| libnice | LGPL-2.1-or-later / MPL-1.1 (dual) | Dynamically linked; include license text and relinking notice |
| GLib 2.0 (`glib-2.0`, `gobject-2.0`) | LGPL-2.1-or-later | Dynamically linked; include license text and relinking notice |
| GoogleTest | BSD-3-Clause | Tests only |

## FFmpeg — license boundary warning

FrameDAG links dynamically against system FFmpeg (`libavformat`, `libavcodec`,
`libavutil`, `libswscale`). `source/core/framedag_base/FFmpegFrameEncoder.cpp`
tries hardware encoders first and then software encoders by name, including
`libvpx`, `libvpx-vp9`, `libaom-av1`, `libsvtav1`, `libopenh264`, `libx264`, and
`libx265`. The `libx264` and `libx265` encoders are GPL-licensed, and common
Linux distribution FFmpeg packages (e.g. Ubuntu's `libavcodec60`) are built
with `--enable-gpl` and include GPL components.

- For binary or container redistribution under Apache-2.0, build and link an
  **LGPL-only** FFmpeg (`--disable-gpl --disable-nonfree`, without
  libx264/libx265) or keep GPL components in a separate process/optional
  package that is not distributed as part of FrameDAG binaries.
  `scripts/build_ffmpeg_lgpl.sh` builds pinned FFmpeg 6.1.2 with those flags
  and verifies that `--enable-gpl`, libx264 and libx265 are absent; the Docker
  build uses it and bundles the resulting shared libraries and license texts.
  `FFmpegFrameEncoder` disables GPL encoders by default; opt in only with
  `-DFRAMEDAG_ENABLE_GPL_ENCODERS=ON` or `FRAMEDAG_ALLOW_GPL_ENCODERS=1`
  (intended for local tests against GPL-enabled system FFmpeg).
- If GPL-enabled FFmpeg is used in a distribution, evaluate and satisfy the
  applicable GPL obligations (including source availability and license
  notices) before shipping.

## Repository / distribution checklist

Include at least the following in any binary or container distribution:

- `LICENSE`
- `NOTICE`
- `THIRD_PARTY_NOTICES.md`
- `third_party/notices/webrtc-m161-NOTICE.txt`
- `third_party/notices/webrtc-m161-libcxx-LICENSE.TXT`
- `third_party/asio/LICENSE_1_0.txt`, `third_party/crow/LICENSE`,
  `third_party/ixwebsocket/LICENSE.txt`
- Applicable license texts for dynamically linked libraries (in particular
  LGPL-2.1 for libnice/GLib, and either LGPL or GPL for FFmpeg as shipped)

The `docker/Dockerfile` runtime stage copies these notices into
`/opt/framedag/share/`.

# Copyright (C) 2026 FrameDAG Platform
# SPDX-License-Identifier: Apache-2.0
#
# Multi-stage Dockerfile for FrameDAG Platform (C++20 control plane + engine worker
# + builtin plugins + zero-copy Python sandbox + LGPL-only FFmpeg).

# --- Stage 1: LGPL-only FFmpeg (no --enable-gpl, no libx264/libx265) ---
FROM ubuntu:24.04 AS ffmpeg-builder

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    ca-certificates \
    git \
    pkg-config \
    nasm \
    yasm \
    libssl-dev \
    zlib1g-dev \
    libvpx-dev \
    libopus-dev \
    libaom-dev \
    libsvtav1-dev \
    libopenh264-dev \
    && rm -rf /var/lib/apt/lists/*

COPY scripts/build_ffmpeg_lgpl.sh /usr/local/bin/build_ffmpeg_lgpl.sh
RUN chmod +x /usr/local/bin/build_ffmpeg_lgpl.sh \
    && /usr/local/bin/build_ffmpeg_lgpl.sh --prefix /opt/ffmpeg --build-dir /tmp/ffmpeg-build

# --- Stage 2: Build FrameDAG Platform ---
FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    ca-certificates \
    cmake \
    curl \
    git \
    ninja-build \
    pkg-config \
    libopencv-dev \
    python3-numpy \
    zlib1g-dev \
    libboost-system-dev \
    libssl-dev \
    libsqlite3-dev \
    nlohmann-json3-dev \
    libgrpc++-dev \
    protobuf-compiler-grpc \
    libprotobuf-dev \
    protobuf-compiler \
    libspdlog-dev \
    libfmt-dev \
    libnice-dev \
    libsrtp2-dev \
    libglib2.0-dev \
    libvpx-dev \
    libopus-dev \
    libaom-dev \
    libsvtav1-dev \
    libopenh264-dev \
    && rm -rf /var/lib/apt/lists/*

COPY --from=ffmpeg-builder /opt/ffmpeg /opt/ffmpeg
ENV PKG_CONFIG_PATH=/opt/ffmpeg/lib/pkgconfig
ENV LD_LIBRARY_PATH=/opt/ffmpeg/lib

WORKDIR /src
COPY . .

ARG FRAMEDAG_CONTRACTS_GIT_TAG=main
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DFRAMEDAG_BUILD_TESTS=OFF \
      -DFRAMEDAG_CONTRACTS_GIT_TAG="${FRAMEDAG_CONTRACTS_GIT_TAG}" \
    && cmake --build build -j"$(nproc)"

# --- Stage 3: Runtime ---
FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    curl \
    openssl \
    python3 \
    python3-numpy \
    zlib1g \
    libopencv-core406t64 \
    libopencv-imgproc406t64 \
    libopencv-imgcodecs406t64 \
    libopencv-video406t64 \
    libopencv-videoio406t64 \
    libboost-system1.83.0 \
    libssl3t64 \
    libsqlite3-0 \
    libgrpc++1.51t64 \
    libprotobuf32t64 \
    libspdlog1.12 \
    libfmt9 \
    libnice10 \
    libsrtp2-1 \
    libglib2.0-0t64 \
    libgobject-2.0-0 \
    libvpx9 \
    libopus0 \
    libaom3 \
    libsvtav1enc1d1 \
    libopenh264-7 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /opt/framedag
COPY --from=builder /src/build/services/control_plane/framedag_control_plane /opt/framedag/bin/
COPY --from=builder /src/build/services/engine_worker/framedag_worker /opt/framedag/bin/
COPY --from=builder /src/build/plugins/*.so /opt/framedag/plugins/
COPY sdk/python /opt/framedag/sdk/python
COPY python_sandbox /opt/framedag/python_sandbox

# Bundled LGPL-only FFmpeg shared libraries and license texts.
COPY --from=ffmpeg-builder /opt/ffmpeg/lib /opt/framedag/lib/ffmpeg
COPY --from=ffmpeg-builder /opt/ffmpeg/share/licenses /opt/framedag/share/licenses/ffmpeg

# License texts and third-party notices required for binary redistribution.
COPY LICENSE NOTICE THIRD_PARTY_NOTICES.md /opt/framedag/share/
COPY LICENSES /opt/framedag/share/LICENSES/

COPY docker/entrypoint.sh /opt/framedag/bin/entrypoint.sh
RUN chmod +x /opt/framedag/bin/entrypoint.sh && mkdir -p /data

ENV LD_LIBRARY_PATH=/opt/framedag/lib/ffmpeg
ENV PYTHONPATH=/opt/framedag/sdk/python:/opt/framedag/python_sandbox
ENV FRAMEDAG_PYTHON_BIN=/usr/bin/python3
ENV FRAMEDAG_DATA_DIR=/data

EXPOSE 4000 50080 50081

ENTRYPOINT ["/opt/framedag/bin/entrypoint.sh"]

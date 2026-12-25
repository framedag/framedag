# Multi-stage Dockerfile for pure C++20 FrameDAG (WebRTC M161)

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

# --- Stage 2: FrameDAG build ---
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
    clang-20 \
    lld-20 \
    libgrpc++-dev \
    protobuf-compiler-grpc \
    libprotobuf-dev \
    libopus-dev \
    libvpx-dev \
    libyuv-dev \
    libspdlog-dev \
    nlohmann-json3-dev \
    libgtest-dev \
    libssl-dev \
    libx11-dev \
    libnice-dev \
    libsrtp2-dev \
    libglib2.0-dev \
    libtomlplusplus-dev \
    libsqlite3-dev \
    zlib1g-dev \
    xz-utils \
    && rm -rf /var/lib/apt/lists/*

COPY --from=ffmpeg-builder /opt/ffmpeg /opt/ffmpeg
ENV PKG_CONFIG_PATH=/opt/ffmpeg/lib/pkgconfig
ENV LD_LIBRARY_PATH=/opt/ffmpeg/lib

WORKDIR /src
COPY . .

RUN ./scripts/fetch_webrtc.sh \
    && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
         -DFRAMEDAG_BUILD_TESTS=OFF \
         -DFRAMEDAG_ENABLE_GPL_ENCODERS=OFF \
         -DCMAKE_PREFIX_PATH=/opt/ffmpeg \
    && cmake --build build -j"$(nproc)"

# --- Stage 3: Runtime ---
FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    libgrpc++1.51t64 \
    libprotobuf32t64 \
    libopus0 \
    libvpx9 \
    libaom3 \
    libsvtav1enc1d1 \
    libopenh264-7 \
    libyuv0 \
    libspdlog1.12 \
    libssl3t64 \
    libnice10 \
    libsrtp2-1 \
    libglib2.0-0t64 \
    libsqlite3-0 \
    zlib1g \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /opt/framedag
COPY --from=builder /src/build/source/core/rtc_adapter/libframedag_rtc_adapter.so /opt/framedag/lib/
COPY --from=builder /src/build/source/cluster_manager/cpp/framedag_cluster_manager /opt/framedag/bin/
COPY --from=builder /src/build/source/agent/webrtc/framedag_webrtc_agent /opt/framedag/bin/
COPY --from=builder /src/build/source/agent/audio/framedag_audio_agent /opt/framedag/bin/
COPY --from=builder /src/build/source/agent/video/framedag_video_agent /opt/framedag/bin/
COPY --from=builder /src/build/source/agent/media_hub/framedag_media_hub /opt/framedag/bin/
COPY --from=builder /src/scripts/start_framedag.sh /opt/framedag/bin/start_framedag.sh

# Bundled LGPL-only FFmpeg shared libraries and license texts.
COPY --from=ffmpeg-builder /opt/ffmpeg/lib /opt/framedag/lib/ffmpeg
COPY --from=ffmpeg-builder /opt/ffmpeg/share/licenses /opt/framedag/share/licenses/ffmpeg

# License texts and third-party notices required for binary redistribution.
COPY LICENSE NOTICE THIRD_PARTY_NOTICES.md /opt/framedag/share/
COPY third_party/notices /opt/framedag/share/third_party-notices/
COPY third_party/asio/LICENSE_1_0.txt third_party/crow/LICENSE third_party/ixwebsocket/LICENSE.txt /opt/framedag/share/third_party-notices/
COPY LICENSES /opt/framedag/share/LICENSES/

ENV LD_LIBRARY_PATH=/opt/framedag/lib:/opt/framedag/lib/ffmpeg
ENV FRAMEDAG_BIN_DIR=/opt/framedag/bin

EXPOSE 10080 50051 50052 50053 50054

CMD ["/opt/framedag/bin/start_framedag.sh", "start"]

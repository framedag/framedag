# Multi-stage Dockerfile for pure C++20 FrameDAG (WebRTC M161)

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
    libavcodec-dev \
    libavformat-dev \
    libavutil-dev \
    libswscale-dev \
    libswresample-dev \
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
    xz-utils \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

RUN ./scripts/fetch_webrtc.sh \
    && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DFRAMEDAG_BUILD_TESTS=OFF \
    && cmake --build build -j"$(nproc)"

FROM ubuntu:24.04 AS runtime

# NOTE: Ubuntu's libav* packages are built with GPL components (libx264/libx265).
# For Apache-2.0-compliant binary redistribution, use an LGPL-only FFmpeg build
# instead; see THIRD_PARTY_NOTICES.md ("FFmpeg license boundary").

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    libgrpc++1.51t64 \
    libprotobuf32t64 \
    libavcodec60 \
    libavutil58 \
    libswscale7 \
    libswresample4 \
    libopus0 \
    libvpx9 \
    libyuv0 \
    libspdlog1.12 \
    libssl3t64 \
    libnice10 \
    libsrtp2-1 \
    libglib2.0-0t64 \
    libsqlite3-0 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /opt/framedag
COPY --from=builder /src/build/source/core/rtc_adapter/libframedag_rtc_adapter.so /opt/framedag/lib/
COPY --from=builder /src/build/source/cluster_manager/cpp/framedag_cluster_manager /opt/framedag/bin/
COPY --from=builder /src/build/source/agent/webrtc/framedag_webrtc_agent /opt/framedag/bin/
COPY --from=builder /src/build/source/agent/audio/framedag_audio_agent /opt/framedag/bin/
COPY --from=builder /src/build/source/agent/video/framedag_video_agent /opt/framedag/bin/
COPY --from=builder /src/build/source/agent/media_hub/framedag_media_hub /opt/framedag/bin/
COPY --from=builder /src/scripts/start_framedag.sh /opt/framedag/bin/start_framedag.sh

# License texts and third-party notices required for binary redistribution.
COPY LICENSE NOTICE THIRD_PARTY_NOTICES.md /opt/framedag/share/
COPY third_party/notices /opt/framedag/share/third_party-notices/
COPY third_party/asio/LICENSE_1_0.txt third_party/crow/LICENSE third_party/ixwebsocket/LICENSE.txt /opt/framedag/share/third_party-notices/

ENV LD_LIBRARY_PATH=/opt/framedag/lib
ENV FRAMEDAG_BIN_DIR=/opt/framedag/bin

EXPOSE 10080 50051 50052 50053 50054

CMD ["/opt/framedag/bin/start_framedag.sh", "start"]

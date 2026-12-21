# Multi-stage Dockerfile for pure C++20 OWT-Server (WebRTC M161)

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
    libboost-dev \
    libboost-system-dev \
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
    && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOWT_BUILD_TESTS=OFF \
    && cmake --build build -j"$(nproc)"

FROM ubuntu:24.04 AS runtime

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
    libboost-system1.83.0 \
    libspdlog1.12 \
    libssl3t64 \
    libnice10 \
    libsrtp2-1 \
    libglib2.0-0t64 \
    libsqlite3-0 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /opt/owt
COPY --from=builder /src/build/source/core/rtc_adapter/libowt_rtc_adapter.so /opt/owt/lib/
COPY --from=builder /src/build/source/cluster_manager/cpp/owt_cluster_manager /opt/owt/bin/
COPY --from=builder /src/build/source/agent/webrtc/cpp/owt_webrtc_agent /opt/owt/bin/
COPY --from=builder /src/build/source/agent/audio/cpp/owt_audio_agent /opt/owt/bin/
COPY --from=builder /src/build/source/agent/video/cpp/owt_video_agent /opt/owt/bin/
COPY --from=builder /src/build/source/agent/conference/cpp/owt_conference_agent /opt/owt/bin/
COPY --from=builder /src/build/source/management_api/cpp/owt_management_api /opt/owt/bin/
COPY --from=builder /src/build/source/portal/cpp/owt_portal /opt/owt/bin/
COPY --from=builder /src/scripts/start_owt_cpp.sh /opt/owt/bin/start_owt_cpp.sh

ENV LD_LIBRARY_PATH=/opt/owt/lib
ENV OWT_BIN_DIR=/opt/owt/bin

EXPOSE 3000 8080 10080 50051 50052 50053 50054

CMD ["/opt/owt/bin/start_owt_cpp.sh", "start"]

cmake_minimum_required(VERSION 3.25)

project(framedag VERSION 6.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

option(FRAMEDAG_BUILD_TESTS "Build FrameDAG C++20 unit and integration tests" ON)
option(FRAMEDAG_ENABLE_SANITIZERS "Enable ASan + UBSan on host C++20 targets" OFF)
option(FRAMEDAG_ENABLE_GPL_ENCODERS "Allow GPL FFmpeg encoders (libx264/libx265) by default; runtime opt-in is FRAMEDAG_ALLOW_GPL_ENCODERS=1" OFF)
set(FRAMEDAG_WEBRTC_DIR "${CMAKE_SOURCE_DIR}/third_party/webrtc-m161" CACHE PATH "Path to unpacked Shiguredo WebRTC M161 directory")

if(FRAMEDAG_ENABLE_GPL_ENCODERS)
  add_compile_definitions(FRAMEDAG_ALLOW_GPL_ENCODERS_DEFAULT=1)
endif()

if(FRAMEDAG_ENABLE_SANITIZERS)
  # Third-party gRPC/Crow and the libc++-built WebRTC adapter trigger known
  # bool/vptr sanitizer false positives; keep ASan + the remaining UBSan checks.
  add_compile_options(-fsanitize=address,undefined -fno-sanitize=bool,vptr -fno-omit-frame-pointer)
  # System gRPC is built without ASan; suppress header-only ASan ABI changes.
  add_compile_definitions(GRPC_ASAN_SUPPRESSED)
  add_link_options(-fsanitize=address,undefined -fno-sanitize=bool,vptr -fno-omit-frame-pointer)
endif()

set(FRAMEDAG_CONTRACTS_ROOT "${CMAKE_SOURCE_DIR}/../framedag-contracts" CACHE PATH "Path to framedag-contracts repository")
if(NOT EXISTS "${FRAMEDAG_CONTRACTS_ROOT}/proto/media_hub.proto")
  message(FATAL_ERROR "framedag-contracts not found at ${FRAMEDAG_CONTRACTS_ROOT}; clone framedag-contracts as sibling or set -DFRAMEDAG_CONTRACTS_ROOT=...")
endif()
add_subdirectory(third_party)
add_subdirectory(source/protos)
add_subdirectory(source/core/common)
add_subdirectory(source/core/rtc_adapter)
add_subdirectory(source/core/framedag_base)
add_subdirectory(source/agent/webrtc)
add_subdirectory(source/agent/audio)
add_subdirectory(source/agent/video)
add_subdirectory(source/agent/recording)
add_subdirectory(source/agent/streaming)
add_subdirectory(source/agent/sip)
add_subdirectory(source/cluster_manager/cpp)
add_subdirectory(source/agent/media_hub)

if(FRAMEDAG_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/core)
  add_subdirectory(tests/webrtc)
  add_subdirectory(tests/mcu)
  add_subdirectory(tests/control)
  add_subdirectory(tests/extensions)
endif()

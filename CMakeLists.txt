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
set(FRAMEDAG_WEBRTC_DIR "${CMAKE_SOURCE_DIR}/third_party/webrtc-m161" CACHE PATH "Path to unpacked Shiguredo WebRTC M161 directory")

if(FRAMEDAG_ENABLE_SANITIZERS)
  # Third-party gRPC/Crow and the libc++-built WebRTC adapter trigger known
  # bool/vptr sanitizer false positives; keep ASan + the remaining UBSan checks.
  add_compile_options(-fsanitize=address,undefined -fno-sanitize=bool,vptr -fno-omit-frame-pointer)
  # System gRPC is built without ASan; suppress header-only ASan ABI changes.
  add_compile_definitions(GRPC_ASAN_SUPPRESSED)
  add_link_options(-fsanitize=address,undefined -fno-sanitize=bool,vptr -fno-omit-frame-pointer)
endif()

add_subdirectory(third_party)
add_subdirectory(source/protos)
add_subdirectory(source/core/net)
add_subdirectory(source/core/common)
add_subdirectory(source/core/auth)
add_subdirectory(source/core/rtc_adapter)
add_subdirectory(source/core/framedag_base)
add_subdirectory(source/agent/webrtc/cpp)
add_subdirectory(source/agent/audio/cpp)
add_subdirectory(source/agent/video/cpp)
add_subdirectory(source/agent/recording/cpp)
add_subdirectory(source/agent/streaming/cpp)
add_subdirectory(source/agent/analytics/cpp)
add_subdirectory(source/agent/sip/cpp)
add_subdirectory(source/cluster_manager/cpp)
add_subdirectory(source/agent/conference/cpp)
add_subdirectory(source/management_api/cpp)
add_subdirectory(source/portal/cpp)

if(FRAMEDAG_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/core)
  add_subdirectory(tests/webrtc)
  add_subdirectory(tests/mcu)
  add_subdirectory(tests/control)
  add_subdirectory(tests/portal)
  add_subdirectory(tests/extensions)
endif()

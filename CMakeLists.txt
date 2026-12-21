cmake_minimum_required(VERSION 3.25)

project(owt_server VERSION 6.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

option(OWT_BUILD_TESTS "Build OWT C++20 unit and integration tests" ON)
set(OWT_WEBRTC_DIR "${CMAKE_SOURCE_DIR}/third_party/webrtc-m161" CACHE PATH "Path to unpacked Shiguredo WebRTC M161 directory")

add_subdirectory(source/protos)
add_subdirectory(source/core/common)
add_subdirectory(source/core/rtc_adapter)
add_subdirectory(source/core/owt_base)
add_subdirectory(source/agent/webrtc/cpp)
add_subdirectory(source/agent/audio/cpp)
add_subdirectory(source/agent/video/cpp)
add_subdirectory(source/cluster_manager/cpp)
add_subdirectory(source/agent/conference/cpp)
add_subdirectory(source/management_api/cpp)

if(OWT_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/core)
  add_subdirectory(tests/webrtc)
  add_subdirectory(tests/mcu)
  add_subdirectory(tests/control)
endif()

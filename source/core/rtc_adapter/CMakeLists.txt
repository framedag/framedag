if(FRAMEDAG_RTC_ADAPTER_STANDALONE)
  cmake_minimum_required(VERSION 3.25)
  project(framedag_rtc_adapter_sub LANGUAGES C CXX)

  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)

  list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/../../../cmake")
  find_package(WebRTC REQUIRED)
  find_package(Threads REQUIRED)

  add_library(framedag_rtc_adapter SHARED
    RtcAdapter.cc
    VideoReceiveAdapter.cc
    VideoSendAdapter.cc
    AudioSendAdapter.cc
  )

  target_include_directories(framedag_rtc_adapter
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}"
      "${CMAKE_CURRENT_SOURCE_DIR}/../common"
      "${CMAKE_CURRENT_SOURCE_DIR}/../framedag_base"
  )

  target_compile_definitions(framedag_rtc_adapter
    PRIVATE
      WEBRTC_POSIX
      WEBRTC_LINUX
      RTC_ENABLE_H265
      _LIBCPP_ABI_NAMESPACE=Cr
      _LIBCPP_ABI_VERSION=2
      _LIBCPP_DISABLE_AVAILABILITY
      _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE
      FRAMEDAG_RTC_ADAPTER_EXPORTS
  )

  target_compile_options(framedag_rtc_adapter
    PRIVATE
      -fvisibility=hidden
      -fvisibility-inlines-hidden
      -nostdinc++
      "-isystem${FRAMEDAG_WEBRTC_LIBCXX_INCLUDE_DIR}"
      -Wno-nullability-completeness
  )

  target_link_libraries(framedag_rtc_adapter
    PRIVATE
      WebRTC::webrtc
      Threads::Threads
      dl
      rt
      m
  )

  target_link_options(framedag_rtc_adapter
    PRIVATE
      "-fuse-ld=${FRAMEDAG_WEBRTC_LLD}"
      -nostdlib++
      -Wl,-Bsymbolic
      -Wl,--exclude-libs,ALL
      "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/rtc_adapter.map"
      -lgcc_s
      -lc
  )
else()
  include(ExternalProject)

  set(RTC_ADAPTER_TOOLCHAIN_FILE "${FRAMEDAG_WEBRTC_DIR}/toolchain.cmake")
  if(NOT EXISTS "${RTC_ADAPTER_TOOLCHAIN_FILE}")
    message(FATAL_ERROR "WebRTC M161 toolchain not found at ${RTC_ADAPTER_TOOLCHAIN_FILE}. Run scripts/fetch_webrtc.sh first.")
  endif()
  include("${RTC_ADAPTER_TOOLCHAIN_FILE}")

  set(RTC_ADAPTER_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/subbuild")
  set(RTC_ADAPTER_SO "${CMAKE_CURRENT_BINARY_DIR}/libframedag_rtc_adapter.so")

  ExternalProject_Add(framedag_rtc_adapter_build
    SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    BINARY_DIR "${RTC_ADAPTER_BUILD_DIR}"
    CMAKE_ARGS
      -G Ninja
      -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
      -DCMAKE_C_COMPILER=${FRAMEDAG_WEBRTC_C_COMPILER}
      -DCMAKE_CXX_COMPILER=${FRAMEDAG_WEBRTC_CXX_COMPILER}
      -DFRAMEDAG_RTC_ADAPTER_STANDALONE=ON
      -DFRAMEDAG_WEBRTC_DIR=${FRAMEDAG_WEBRTC_DIR}
    BUILD_ALWAYS TRUE
    BUILD_BYPRODUCTS "${RTC_ADAPTER_SO}"
    INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${RTC_ADAPTER_BUILD_DIR}/libframedag_rtc_adapter.so"
      "${RTC_ADAPTER_SO}"
  )

  add_library(framedag_rtc_adapter SHARED IMPORTED GLOBAL)
  set_target_properties(framedag_rtc_adapter PROPERTIES
    IMPORTED_LOCATION "${RTC_ADAPTER_SO}"
    INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR};${CMAKE_CURRENT_SOURCE_DIR}/../framedag_base"
  )
  add_dependencies(framedag_rtc_adapter framedag_rtc_adapter_build)
endif()

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)

pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale)

find_path(LIBYUV_INCLUDE_DIR NAMES libyuv.h)
find_library(LIBYUV_LIBRARY NAMES yuv)
if(NOT LIBYUV_INCLUDE_DIR OR NOT LIBYUV_LIBRARY)
  message(FATAL_ERROR "libyuv development files not found")
endif()

add_library(framedag_base STATIC
  AudioUtilitiesNew.cpp
  FFmpegFrameDecoder.cpp
  FFmpegFrameEncoder.cpp
  FrameConverter.cpp
  I420BufferManager.cpp
  MediaFrameMulticaster.cpp
  MediaFramePipeline.cpp
  MediaRecorder.cpp
  SsrcGenerator.cc
  selector/AudioRanker.cpp
  selector/VideoQualitySwitch.cpp
  internal/TransportBase.cpp
  internal/TransportServer.cpp
  internal/TransportClient.cpp
  internal/InternalServer.cpp
  internal/InternalClient.cpp
)

target_include_directories(framedag_base
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/selector"
    "${CMAKE_CURRENT_SOURCE_DIR}/internal"
    "${LIBYUV_INCLUDE_DIR}"
)

target_link_libraries(framedag_base
  PUBLIC
    framedag_common
    framedag_asio
    framedag_rtc_adapter
    PkgConfig::FFMPEG
    OpenSSL::SSL
    OpenSSL::Crypto
    "${LIBYUV_LIBRARY}"
    Threads::Threads
)

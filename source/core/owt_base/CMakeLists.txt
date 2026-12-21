find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavcodec libavutil libswscale)

find_path(LIBYUV_INCLUDE_DIR NAMES libyuv.h)
find_library(LIBYUV_LIBRARY NAMES yuv)
if(NOT LIBYUV_INCLUDE_DIR OR NOT LIBYUV_LIBRARY)
  message(FATAL_ERROR "libyuv development files not found")
endif()

add_library(owt_base STATIC
  AudioUtilitiesNew.cpp
  FFmpegFrameDecoder.cpp
  FFmpegFrameEncoder.cpp
  FrameConverter.cpp
  I420BufferManager.cpp
  MediaFrameMulticaster.cpp
  MediaFramePipeline.cpp
  SsrcGenerator.cc
  selector/AudioRanker.cpp
  selector/VideoQualitySwitch.cpp
)

target_include_directories(owt_base
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/selector"
    "${LIBYUV_INCLUDE_DIR}"
)

target_link_libraries(owt_base
  PUBLIC
    owt_common
    owt_rtc_adapter
    PkgConfig::FFMPEG
    "${LIBYUV_LIBRARY}"
    Threads::Threads
)

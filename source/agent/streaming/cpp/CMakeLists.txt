find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)

add_library(owt_streaming_agent_lib STATIC
  StreamingMuxer.cpp
  StreamingDemuxer.cpp
  StreamingAgentService.cpp
)

target_include_directories(owt_streaming_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_streaming_agent_lib
  PUBLIC
    owt_base
    owt_common
    owt_protos
    PkgConfig::GRPC
    PkgConfig::FFMPEG
    Threads::Threads
)

add_executable(owt_streaming_agent main.cpp)
target_link_libraries(owt_streaming_agent PRIVATE owt_streaming_agent_lib owt_cluster_client)

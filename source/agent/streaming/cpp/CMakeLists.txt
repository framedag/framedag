find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)

add_library(framedag_streaming_agent_lib STATIC
  StreamingMuxer.cpp
  StreamingDemuxer.cpp
  StreamingAgentService.cpp
)

target_include_directories(framedag_streaming_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_streaming_agent_lib
  PUBLIC
    framedag_base
    framedag_common
    framedag_protos
    PkgConfig::GRPC
    PkgConfig::FFMPEG
    Threads::Threads
)

add_executable(framedag_streaming_agent main.cpp)
target_link_libraries(framedag_streaming_agent PRIVATE framedag_streaming_agent_lib framedag_cluster_client)

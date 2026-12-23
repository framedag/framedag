find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(framedag_video_agent_lib STATIC
  VideoLayoutEngine.cpp
  SoftVideoCompositor.cpp
  VideoMixerEngine.cpp
  VideoAgentConfig.cpp
  VideoAgentService.cpp
)

target_include_directories(framedag_video_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_video_agent_lib
  PUBLIC
    framedag_base
    framedag_protos
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(framedag_video_agent main.cpp)
target_link_libraries(framedag_video_agent PRIVATE framedag_video_agent_lib framedag_cluster_client)

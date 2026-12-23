find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)
pkg_check_modules(SWRESAMPLE REQUIRED IMPORTED_TARGET libswresample)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(framedag_audio_agent_lib STATIC
  AudioCodec.cpp
  AudioMixerEngine.cpp
  AudioAgentConfig.cpp
  AudioAgentService.cpp
)

target_include_directories(framedag_audio_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_audio_agent_lib
  PUBLIC
    framedag_base
    framedag_protos
    PkgConfig::OPUS
    PkgConfig::SWRESAMPLE
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(framedag_audio_agent main.cpp)
target_link_libraries(framedag_audio_agent PRIVATE framedag_audio_agent_lib framedag_cluster_client)

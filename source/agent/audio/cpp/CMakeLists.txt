find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)
pkg_check_modules(SWRESAMPLE REQUIRED IMPORTED_TARGET libswresample)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(owt_audio_agent_lib STATIC
  AudioCodec.cpp
  AudioMixerEngine.cpp
  AudioAgentConfig.cpp
  AudioAgentService.cpp
)

target_include_directories(owt_audio_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_audio_agent_lib
  PUBLIC
    owt_base
    owt_protos
    PkgConfig::OPUS
    PkgConfig::SWRESAMPLE
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(owt_audio_agent main.cpp)
target_link_libraries(owt_audio_agent PRIVATE owt_audio_agent_lib owt_cluster_client)

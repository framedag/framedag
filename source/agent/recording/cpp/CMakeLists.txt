find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(owt_recording_agent_lib STATIC
  RecordingAgentService.cpp
)

target_include_directories(owt_recording_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_recording_agent_lib
  PUBLIC
    owt_base
    owt_common
    owt_protos
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(owt_recording_agent main.cpp)
target_link_libraries(owt_recording_agent PRIVATE owt_recording_agent_lib owt_cluster_client)

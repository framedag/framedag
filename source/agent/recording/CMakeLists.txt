find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)
find_package(nlohmann_json 3 REQUIRED)

add_library(framedag_recording_agent_lib STATIC
  RecordingAgentService.cpp
)

target_include_directories(framedag_recording_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_recording_agent_lib
  PUBLIC
    framedag_base
    framedag_common
    framedag_protos
    PkgConfig::GRPC
    nlohmann_json::nlohmann_json
    Threads::Threads
)

add_executable(framedag_recording_agent main.cpp)
target_link_libraries(framedag_recording_agent PRIVATE framedag_recording_agent_lib framedag_cluster_client)

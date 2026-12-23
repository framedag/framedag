find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json 3 REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(framedag_analytics_agent_lib STATIC
  BuiltinAnalyzers.cpp
  AnalyticsAgentService.cpp
)

target_include_directories(framedag_analytics_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_analytics_agent_lib
  PUBLIC
    framedag_base
    framedag_audio_agent_lib
    framedag_common
    framedag_protos
    nlohmann_json::nlohmann_json
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(framedag_analytics_agent main.cpp)
target_link_libraries(framedag_analytics_agent PRIVATE framedag_analytics_agent_lib framedag_cluster_client)

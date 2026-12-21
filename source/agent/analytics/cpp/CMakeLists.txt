find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json 3 REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(owt_analytics_agent_lib STATIC
  BuiltinAnalyzers.cpp
  AnalyticsAgentService.cpp
)

target_include_directories(owt_analytics_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_analytics_agent_lib
  PUBLIC
    owt_base
    owt_audio_agent_lib
    owt_common
    owt_protos
    nlohmann_json::nlohmann_json
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(owt_analytics_agent main.cpp)
target_link_libraries(owt_analytics_agent PRIVATE owt_analytics_agent_lib owt_cluster_client)

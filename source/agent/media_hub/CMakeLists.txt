find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json 3 REQUIRED)

pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(framedag_media_hub_lib STATIC
  MediaHubConfig.cpp
  CascadeBridge.cpp
  MediaAgentBridge.cpp
  MediaHubService.cpp
)

target_include_directories(framedag_media_hub_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_media_hub_lib
  PUBLIC
    framedag_base
    framedag_common
    framedag_protos
    nlohmann_json::nlohmann_json
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(framedag_media_hub main.cpp)
target_link_libraries(framedag_media_hub PRIVATE framedag_media_hub_lib framedag_cluster_client)

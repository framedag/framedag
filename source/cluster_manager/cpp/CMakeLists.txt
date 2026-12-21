find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(owt_cluster_manager_lib STATIC
  ClusterManagerConfig.cpp
  ClusterScheduler.cpp
  ClusterManagerService.cpp
)

target_include_directories(owt_cluster_manager_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_cluster_manager_lib
  PUBLIC
    owt_common
    owt_protos
    PkgConfig::GRPC
    Threads::Threads
)

add_library(owt_cluster_client STATIC
  ClusterWorkerClient.cpp
)

target_include_directories(owt_cluster_client
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_cluster_client
  PUBLIC
    owt_common
    owt_protos
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(owt_cluster_manager main.cpp)
target_link_libraries(owt_cluster_manager PRIVATE owt_cluster_manager_lib)

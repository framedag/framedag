find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(nlohmann_json 3 REQUIRED)

pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(framedag_portal_lib STATIC
  PortalConfig.cpp
  PortalServer.cpp
  WhipWhepHandler.cpp
)

target_include_directories(framedag_portal_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_portal_lib
  PUBLIC
    framedag_common
    framedag_net
    framedag_auth
    framedag_protos
    framedag_cluster_client
    OpenSSL::SSL
    OpenSSL::Crypto
    nlohmann_json::nlohmann_json
    ixwebsocket
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(framedag_portal main.cpp)
target_link_libraries(framedag_portal PRIVATE framedag_portal_lib)

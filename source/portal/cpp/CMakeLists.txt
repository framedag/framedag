find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(nlohmann_json 3 REQUIRED)
find_package(Boost REQUIRED COMPONENTS system)

pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(owt_portal_lib STATIC
  PortalConfig.cpp
  PortalServer.cpp
  WhipWhepHandler.cpp
)

target_include_directories(owt_portal_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_portal_lib
  PUBLIC
    owt_common
    owt_auth
    owt_protos
    owt_cluster_client
    OpenSSL::SSL
    OpenSSL::Crypto
    nlohmann_json::nlohmann_json
    Boost::system
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(owt_portal main.cpp)
target_link_libraries(owt_portal PRIVATE owt_portal_lib)

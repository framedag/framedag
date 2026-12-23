find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(nlohmann_json 3 REQUIRED)

pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(framedag_management_api_lib STATIC
  ManagementApiConfig.cpp
  ManagementStore.cpp
  ManagementApiServer.cpp
)

target_include_directories(framedag_management_api_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_management_api_lib
  PUBLIC
    framedag_common
    framedag_net
    framedag_auth
    framedag_protos
    SQLite::SQLite3
    OpenSSL::SSL
    OpenSSL::Crypto
    nlohmann_json::nlohmann_json
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(framedag_management_api main.cpp)
target_link_libraries(framedag_management_api PRIVATE framedag_management_api_lib)

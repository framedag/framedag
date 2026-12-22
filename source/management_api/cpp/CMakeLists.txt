find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(nlohmann_json 3 REQUIRED)
find_package(Boost REQUIRED COMPONENTS system)

pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(owt_management_api_lib STATIC
  ManagementApiConfig.cpp
  ManagementStore.cpp
  ManagementApiServer.cpp
)

target_include_directories(owt_management_api_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_management_api_lib
  PUBLIC
    owt_common
    owt_auth
    owt_protos
    SQLite::SQLite3
    OpenSSL::SSL
    OpenSSL::Crypto
    nlohmann_json::nlohmann_json
    Boost::system
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(owt_management_api main.cpp)
target_link_libraries(owt_management_api PRIVATE owt_management_api_lib)

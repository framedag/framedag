find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(nlohmann_json 3 REQUIRED)

add_library(framedag_auth STATIC
  Crypto.cpp
  Jwt.cpp
  JwksClient.cpp
)

target_include_directories(framedag_auth
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_auth
  PUBLIC
    framedag_common
    OpenSSL::SSL
    OpenSSL::Crypto
    nlohmann_json::nlohmann_json
    ixwebsocket
    Threads::Threads
)

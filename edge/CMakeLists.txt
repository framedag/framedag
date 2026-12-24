cmake_minimum_required(VERSION 3.25)
project(framedag_edge VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(FRAMEDAG_EDGE_TOP_LEVEL ON)
else()
  set(FRAMEDAG_EDGE_TOP_LEVEL OFF)
endif()

if(FRAMEDAG_EDGE_TOP_LEVEL)
  option(FRAMEDAG_EDGE_BUILD_TESTS "Build framedag-edge tests" ON)
  set(_edge_core_root "${CMAKE_CURRENT_SOURCE_DIR}/../framedag")
  set(_edge_core_build "${_edge_core_root}/build")
else()
  if(FRAMEDAG_BUILD_TESTS)
    set(FRAMEDAG_EDGE_BUILD_TESTS ON)
  else()
    set(FRAMEDAG_EDGE_BUILD_TESTS OFF)
  endif()
  set(_edge_core_root "${CMAKE_CURRENT_SOURCE_DIR}/..")
  set(_edge_core_build "${CMAKE_BINARY_DIR}")
endif()
set(FRAMEDAG_CORE_ROOT "${_edge_core_root}" CACHE PATH "Path to framedag source root")
set(FRAMEDAG_CORE_BUILD "${_edge_core_build}" CACHE PATH "Path to framedag build directory")

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(nlohmann_json 3 REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)
pkg_check_modules(PROTOBUF REQUIRED IMPORTED_TARGET protobuf)
pkg_check_modules(SPDLOG REQUIRED IMPORTED_TARGET spdlog)
if(FRAMEDAG_EDGE_BUILD_TESTS)
  find_package(GTest REQUIRED)
  pkg_check_modules(EDGE_FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale)
  pkg_check_modules(EDGE_OPUS REQUIRED IMPORTED_TARGET opus)
  pkg_check_modules(EDGE_SWRESAMPLE REQUIRED IMPORTED_TARGET libswresample)
  pkg_check_modules(EDGE_NICE REQUIRED IMPORTED_TARGET nice)
  pkg_check_modules(EDGE_SRTP2 REQUIRED IMPORTED_TARGET libsrtp2)
  pkg_check_modules(EDGE_GLIB2 REQUIRED IMPORTED_TARGET glib-2.0 gobject-2.0)
endif()
if(NOT TARGET framedag_asio)
  add_library(framedag_asio INTERFACE)
  target_include_directories(framedag_asio INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/asio/include")
  target_compile_definitions(framedag_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED)
  target_link_libraries(framedag_asio INTERFACE Threads::Threads)
endif()

if(NOT TARGET framedag_crow)
  add_library(framedag_crow INTERFACE)
  target_include_directories(framedag_crow INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/crow/include")
  target_compile_definitions(framedag_crow INTERFACE CROW_ENABLE_SSL CROW_ENFORCE_WS_SPEC)
  target_link_libraries(framedag_crow INTERFACE framedag_asio OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
endif()

if(NOT TARGET ixwebsocket)
  set(USE_TLS ON CACHE BOOL "" FORCE)
  set(USE_ZLIB OFF CACHE BOOL "" FORCE)
  set(USE_ASYNC_DNS ON CACHE BOOL "" FORCE)
  set(BUILD_DEMO OFF CACHE BOOL "" FORCE)
  set(IXWEBSOCKET_INSTALL OFF CACHE BOOL "" FORCE)
  set(IXWEBSOCKET_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
  add_subdirectory(third_party/ixwebsocket EXCLUDE_FROM_ALL)
endif()

find_program(PROTOC_EXECUTABLE protoc REQUIRED)
find_program(GRPC_CPP_PLUGIN grpc_cpp_plugin REQUIRED)
file(GLOB EDGE_PROTO_FILES "${CMAKE_CURRENT_SOURCE_DIR}/contracts/proto/*.proto")
set(EDGE_PROTO_SRCS "")
set(EDGE_PROTO_HDRS "")
set(EDGE_PROTO_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/contracts/proto")
file(MAKE_DIRECTORY "${EDGE_PROTO_GEN_DIR}")
foreach(PROTO_PATH IN LISTS EDGE_PROTO_FILES)
  get_filename_component(PROTO_NAME "${PROTO_PATH}" NAME_WE)
  set(PB_CC "${EDGE_PROTO_GEN_DIR}/${PROTO_NAME}.pb.cc")
  set(PB_H "${EDGE_PROTO_GEN_DIR}/${PROTO_NAME}.pb.h")
  set(GRPC_CC "${EDGE_PROTO_GEN_DIR}/${PROTO_NAME}.grpc.pb.cc")
  set(GRPC_H "${EDGE_PROTO_GEN_DIR}/${PROTO_NAME}.grpc.pb.h")
  add_custom_command(
    OUTPUT "${PB_CC}" "${PB_H}" "${GRPC_CC}" "${GRPC_H}"
    COMMAND "${PROTOC_EXECUTABLE}"
      "--proto_path=${CMAKE_CURRENT_SOURCE_DIR}/contracts/proto"
      "--cpp_out=${EDGE_PROTO_GEN_DIR}"
      "--grpc_out=${EDGE_PROTO_GEN_DIR}"
      "--experimental_allow_proto3_optional"
      "--plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN}"
      "${PROTO_PATH}"
    DEPENDS "${PROTO_PATH}"
    COMMENT "Generating edge protobuf/gRPC sources for ${PROTO_PATH}"
    VERBATIM
  )
  list(APPEND EDGE_PROTO_SRCS "${PB_CC}" "${GRPC_CC}")
  list(APPEND EDGE_PROTO_HDRS "${PB_H}" "${GRPC_H}")
endforeach()
add_library(framedag_edge_protos STATIC ${EDGE_PROTO_SRCS} ${EDGE_PROTO_HDRS})
target_include_directories(framedag_edge_protos PUBLIC "${EDGE_PROTO_GEN_DIR}")
target_link_libraries(framedag_edge_protos PUBLIC PkgConfig::GRPC PkgConfig::PROTOBUF)
target_compile_options(framedag_edge_protos PRIVATE -Wno-deprecated-declarations)

add_library(framedag_edge_common STATIC sdk/common/Metrics.cpp)
target_include_directories(framedag_edge_common PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sdk/common")
target_link_libraries(framedag_edge_common PUBLIC PkgConfig::SPDLOG framedag_asio framedag_crow Threads::Threads)

add_library(framedag_edge_net STATIC sdk/net/NetHttp.cpp sdk/net/CrowBridge.cpp)
target_include_directories(framedag_edge_net PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sdk/net")
target_link_libraries(framedag_edge_net PUBLIC framedag_edge_common framedag_crow)

add_library(framedag_edge_auth STATIC sdk/auth/Crypto.cpp sdk/auth/Jwt.cpp sdk/auth/JwksClient.cpp)
target_include_directories(framedag_edge_auth PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sdk/auth")
target_link_libraries(framedag_edge_auth PUBLIC framedag_edge_common OpenSSL::SSL OpenSSL::Crypto nlohmann_json::nlohmann_json ixwebsocket Threads::Threads)

add_library(framedag_edge_cluster STATIC sdk/cluster/ClusterWorkerClient.cpp)
target_include_directories(framedag_edge_cluster PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sdk/cluster")
target_link_libraries(framedag_edge_cluster PUBLIC framedag_edge_common framedag_edge_protos PkgConfig::GRPC Threads::Threads)

add_library(framedag_management_api_lib STATIC
  management_api/ManagementApiConfig.cpp
  management_api/ManagementStore.cpp
  management_api/ManagementApiServer.cpp
)
target_include_directories(framedag_management_api_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/management_api")
target_link_libraries(framedag_management_api_lib PUBLIC
  framedag_edge_common framedag_edge_net framedag_edge_auth framedag_edge_protos
  SQLite::SQLite3 OpenSSL::SSL OpenSSL::Crypto nlohmann_json::nlohmann_json
  PkgConfig::GRPC Threads::Threads
)
add_executable(framedag_management_api management_api/main.cpp)
target_link_libraries(framedag_management_api PRIVATE framedag_management_api_lib)

add_library(framedag_portal_lib STATIC
  portal/PortalConfig.cpp
  portal/PortalServer.cpp
  portal/WhipWhepHandler.cpp
)
target_include_directories(framedag_portal_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/portal")
target_link_libraries(framedag_portal_lib PUBLIC
  framedag_edge_common framedag_edge_net framedag_edge_auth framedag_edge_protos
  framedag_edge_cluster OpenSSL::SSL OpenSSL::Crypto nlohmann_json::nlohmann_json
  ixwebsocket PkgConfig::GRPC Threads::Threads
)
add_executable(framedag_portal portal/main.cpp)
target_link_libraries(framedag_portal PRIVATE framedag_portal_lib)

if(FRAMEDAG_EDGE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

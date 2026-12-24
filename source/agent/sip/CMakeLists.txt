find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(framedag_sip_gateway_lib STATIC
  SipMessage.cpp
  SipRtpBridge.cpp
  SipGatewayService.cpp
)

target_include_directories(framedag_sip_gateway_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_sip_gateway_lib
  PUBLIC
    framedag_base
    framedag_common
    framedag_protos
    OpenSSL::Crypto
    framedag_asio
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(framedag_sip_gateway main.cpp)
target_link_libraries(framedag_sip_gateway PRIVATE framedag_sip_gateway_lib framedag_cluster_client)

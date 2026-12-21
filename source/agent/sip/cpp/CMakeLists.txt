find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Boost REQUIRED COMPONENTS system)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(owt_sip_gateway_lib STATIC
  SipMessage.cpp
  SipRtpBridge.cpp
  SipGatewayService.cpp
)

target_include_directories(owt_sip_gateway_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_sip_gateway_lib
  PUBLIC
    owt_base
    owt_common
    owt_protos
    OpenSSL::Crypto
    Boost::system
    PkgConfig::GRPC
    Threads::Threads
)

add_executable(owt_sip_gateway main.cpp)
target_link_libraries(owt_sip_gateway PRIVATE owt_sip_gateway_lib owt_cluster_client)

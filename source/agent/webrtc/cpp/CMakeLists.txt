find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)

pkg_check_modules(NICE REQUIRED IMPORTED_TARGET nice)
pkg_check_modules(SRTP2 REQUIRED IMPORTED_TARGET libsrtp2)
pkg_check_modules(GLIB2 REQUIRED IMPORTED_TARGET glib-2.0 gobject-2.0)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(owt_webrtc_agent_lib STATIC
  DtlsSrtpTransport.cpp
  IceTransport.cpp
  SdpEngine.cpp
  WebRtcTransport.cpp
  WebRtcAgentConfig.cpp
  WebRtcAgentService.cpp
)

target_include_directories(owt_webrtc_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_webrtc_agent_lib
  PUBLIC
    owt_base
    owt_protos
    PkgConfig::NICE
    PkgConfig::SRTP2
    PkgConfig::GLIB2
    PkgConfig::GRPC
    owt_asio
    OpenSSL::SSL
    OpenSSL::Crypto
    Threads::Threads
)

add_executable(owt_webrtc_agent main.cpp)
target_link_libraries(owt_webrtc_agent PRIVATE owt_webrtc_agent_lib owt_cluster_client)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)

pkg_check_modules(NICE REQUIRED IMPORTED_TARGET nice)
pkg_check_modules(SRTP2 REQUIRED IMPORTED_TARGET libsrtp2)
pkg_check_modules(GLIB2 REQUIRED IMPORTED_TARGET glib-2.0 gobject-2.0)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

add_library(framedag_webrtc_agent_lib STATIC
  DtlsSrtpTransport.cpp
  IceTransport.cpp
  SdpEngine.cpp
  WebRtcTransport.cpp
  WebRtcAgentConfig.cpp
  WebRtcAgentService.cpp
)

target_include_directories(framedag_webrtc_agent_lib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_webrtc_agent_lib
  PUBLIC
    framedag_base
    framedag_protos
    PkgConfig::NICE
    PkgConfig::SRTP2
    PkgConfig::GLIB2
    PkgConfig::GRPC
    framedag_asio
    OpenSSL::SSL
    OpenSSL::Crypto
    Threads::Threads
)

add_executable(framedag_webrtc_agent main.cpp)
target_link_libraries(framedag_webrtc_agent PRIVATE framedag_webrtc_agent_lib framedag_cluster_client)

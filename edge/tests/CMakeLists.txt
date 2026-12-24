set(EDGE_TEST_CORE_INCLUDES
  "${FRAMEDAG_CORE_ROOT}/source/agent/audio"
  "${FRAMEDAG_CORE_ROOT}/source/agent/video"
  "${FRAMEDAG_CORE_ROOT}/source/agent/webrtc"
  "${FRAMEDAG_CORE_ROOT}/source/agent/media_hub"
  "${FRAMEDAG_CORE_ROOT}/source/agent/recording"
  "${FRAMEDAG_CORE_ROOT}/source/agent/streaming"
  "${FRAMEDAG_CORE_ROOT}/source/agent/sip"
  "${FRAMEDAG_CORE_ROOT}/source/cluster_manager/cpp"
  "${FRAMEDAG_CORE_ROOT}/source/core/framedag_base"
  "${FRAMEDAG_CORE_ROOT}/source/core/framedag_base/internal"
  "${FRAMEDAG_CORE_ROOT}/source/core/common"
  "${FRAMEDAG_CORE_ROOT}/third_party/asio/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/support"
)
set(RTC_ADAPTER_DIR "${FRAMEDAG_CORE_BUILD}/source/core/rtc_adapter")

if(TARGET framedag_media_hub_lib)
  set(EDGE_CORE_MEDIA_LIBS
    framedag_cluster_manager_lib
    framedag_media_hub_lib
    framedag_webrtc_agent_lib
    framedag_audio_agent_lib
    framedag_video_agent_lib
    framedag_streaming_agent_lib
    framedag_recording_agent_lib
    framedag_sip_gateway_lib
    framedag_base
    framedag_common
    framedag_rtc_adapter
  )
else()
  set(EDGE_CORE_MEDIA_LIBS
    "${FRAMEDAG_CORE_BUILD}/source/cluster_manager/cpp/libframedag_cluster_manager_lib.a"
    "${FRAMEDAG_CORE_BUILD}/source/agent/media_hub/libframedag_media_hub_lib.a"
    "${FRAMEDAG_CORE_BUILD}/source/agent/webrtc/libframedag_webrtc_agent_lib.a"
    "${FRAMEDAG_CORE_BUILD}/source/agent/audio/libframedag_audio_agent_lib.a"
    "${FRAMEDAG_CORE_BUILD}/source/agent/video/libframedag_video_agent_lib.a"
    "${FRAMEDAG_CORE_BUILD}/source/agent/streaming/libframedag_streaming_agent_lib.a"
    "${FRAMEDAG_CORE_BUILD}/source/agent/recording/libframedag_recording_agent_lib.a"
    "${FRAMEDAG_CORE_BUILD}/source/agent/sip/libframedag_sip_gateway_lib.a"
    "${FRAMEDAG_CORE_BUILD}/source/core/framedag_base/libframedag_base.a"
    "${FRAMEDAG_CORE_BUILD}/source/core/common/libframedag_common.a"
    "${FRAMEDAG_CORE_BUILD}/source/core/rtc_adapter/libframedag_rtc_adapter.so"
  )
endif()
set(EDGE_CORE_EXTRA_LIBS
  PkgConfig::EDGE_FFMPEG
  PkgConfig::EDGE_OPUS
  PkgConfig::EDGE_SWRESAMPLE
  PkgConfig::EDGE_NICE
  PkgConfig::EDGE_SRTP2
  PkgConfig::EDGE_GLIB2
  OpenSSL::SSL
  OpenSSL::Crypto
  ixwebsocket
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
find_library(EDGE_LIBYUV_LIBRARY NAMES yuv REQUIRED)
list(APPEND EDGE_CORE_EXTRA_LIBS "${EDGE_LIBYUV_LIBRARY}")

function(edge_add_test NAME)
  add_executable(${NAME} ${ARGN})
  target_include_directories(${NAME} PRIVATE ${EDGE_TEST_CORE_INCLUDES})
  target_link_libraries(${NAME} PRIVATE
    framedag_portal_lib
    framedag_management_api_lib
    framedag_edge_protos
    ${EDGE_CORE_MEDIA_LIBS}
    ${EDGE_CORE_EXTRA_LIBS}
  )
  set_target_properties(${NAME} PROPERTIES BUILD_RPATH "${RTC_ADAPTER_DIR}")
  add_test(NAME ${NAME} COMMAND ${NAME})
  set_tests_properties(${NAME} PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${RTC_ADAPTER_DIR}"
    TIMEOUT 60
  )
endfunction()

edge_add_test(test_management_api test_management_api.cpp)
edge_add_test(test_auth_and_oidc test_auth_and_oidc.cpp)
edge_add_test(test_p1_reliability test_p1_reliability.cpp)
edge_add_test(test_portal_e2e test_portal_e2e.cpp)
edge_add_test(test_streaming_and_whip_whep test_streaming_and_whip_whep.cpp)
add_executable(test_tls_wss_https test_tls_wss_https.cpp)
target_compile_definitions(test_tls_wss_https PRIVATE FRAMEDAG_DEMO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../demo")
target_include_directories(test_tls_wss_https PRIVATE ${EDGE_TEST_CORE_INCLUDES})
target_link_libraries(test_tls_wss_https PRIVATE
  framedag_portal_lib
  framedag_management_api_lib
  framedag_edge_protos
  ${EDGE_CORE_MEDIA_LIBS}
  ${EDGE_CORE_EXTRA_LIBS}
)
set_target_properties(test_tls_wss_https PROPERTIES BUILD_RPATH "${RTC_ADAPTER_DIR}")
add_test(NAME test_tls_wss_https COMMAND test_tls_wss_https)
set_tests_properties(test_tls_wss_https PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${RTC_ADAPTER_DIR}"
  TIMEOUT 60
)

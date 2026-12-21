find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

add_executable(test_portal_e2e test_portal_e2e.cpp)
target_link_libraries(test_portal_e2e PRIVATE
  owt_portal_lib
  owt_management_api_lib
  owt_conference_agent_lib
  owt_cluster_manager_lib
  owt_webrtc_agent_lib
  owt_audio_agent_lib
  owt_video_agent_lib
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_portal_e2e COMMAND test_portal_e2e)
set_tests_properties(test_portal_e2e PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

add_executable(test_tls_wss_https test_tls_wss_https.cpp)
target_compile_definitions(test_tls_wss_https PRIVATE OWT_DEMO_DIR="${CMAKE_SOURCE_DIR}/demo")
target_link_libraries(test_tls_wss_https PRIVATE
  owt_portal_lib
  owt_management_api_lib
  owt_conference_agent_lib
  owt_cluster_manager_lib
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_tls_wss_https COMMAND test_tls_wss_https)
set_tests_properties(test_tls_wss_https PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

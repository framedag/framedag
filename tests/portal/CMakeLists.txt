find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

add_executable(test_portal_e2e test_portal_e2e.cpp)
target_link_libraries(test_portal_e2e PRIVATE
  framedag_portal_lib
  framedag_management_api_lib
  framedag_conference_agent_lib
  framedag_cluster_manager_lib
  framedag_webrtc_agent_lib
  framedag_audio_agent_lib
  framedag_video_agent_lib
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
target_compile_definitions(test_tls_wss_https PRIVATE FRAMEDAG_DEMO_DIR="${CMAKE_SOURCE_DIR}/demo")
target_link_libraries(test_tls_wss_https PRIVATE
  framedag_portal_lib
  framedag_management_api_lib
  framedag_conference_agent_lib
  framedag_cluster_manager_lib
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_tls_wss_https COMMAND test_tls_wss_https)
set_tests_properties(test_tls_wss_https PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

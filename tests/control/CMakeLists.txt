find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

function(framedag_add_control_test TEST_NAME SRC_FILE)
  add_executable("${TEST_NAME}" "${SRC_FILE}")
  target_link_libraries("${TEST_NAME}" PRIVATE
    framedag_cluster_manager_lib
    framedag_conference_agent_lib
    framedag_management_api_lib
    framedag_webrtc_agent_lib
    framedag_audio_agent_lib
    framedag_video_agent_lib
    ixwebsocket
    GTest::gtest_main
    GTest::gtest
    Threads::Threads
  )
  add_test(NAME "${TEST_NAME}" COMMAND "${TEST_NAME}")
  set_tests_properties("${TEST_NAME}" PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
    TIMEOUT 30
  )
endfunction()

framedag_add_control_test(test_cluster_manager test_cluster_manager.cpp)
framedag_add_control_test(test_conference_agent test_conference_agent.cpp)
framedag_add_control_test(test_management_api test_management_api.cpp)
framedag_add_control_test(test_auth_and_oidc test_auth_and_oidc.cpp)

add_executable(test_p1_reliability test_p1_reliability.cpp)
target_link_libraries(test_p1_reliability PRIVATE
  framedag_cluster_manager_lib
  framedag_cluster_client
  framedag_conference_agent_lib
  framedag_management_api_lib
  framedag_portal_lib
  ixwebsocket
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_p1_reliability COMMAND test_p1_reliability)
set_tests_properties(test_p1_reliability PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

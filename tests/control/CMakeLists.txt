find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

function(owt_add_control_test TEST_NAME SRC_FILE)
  add_executable("${TEST_NAME}" "${SRC_FILE}")
  target_link_libraries("${TEST_NAME}" PRIVATE
    owt_cluster_manager_lib
    owt_conference_agent_lib
    owt_management_api_lib
    owt_webrtc_agent_lib
    owt_audio_agent_lib
    owt_video_agent_lib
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

owt_add_control_test(test_cluster_manager test_cluster_manager.cpp)
owt_add_control_test(test_conference_agent test_conference_agent.cpp)
owt_add_control_test(test_management_api test_management_api.cpp)
owt_add_control_test(test_auth_and_oidc test_auth_and_oidc.cpp)

add_executable(test_p1_reliability test_p1_reliability.cpp)
target_link_libraries(test_p1_reliability PRIVATE
  owt_cluster_manager_lib
  owt_cluster_client
  owt_conference_agent_lib
  owt_management_api_lib
  owt_portal_lib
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

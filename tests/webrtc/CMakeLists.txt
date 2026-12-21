find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

function(owt_add_webrtc_test TEST_NAME SRC_FILE)
  add_executable("${TEST_NAME}" "${SRC_FILE}")
  target_link_libraries("${TEST_NAME}" PRIVATE owt_webrtc_agent_lib GTest::gtest_main GTest::gtest Threads::Threads)
  add_test(NAME "${TEST_NAME}" COMMAND "${TEST_NAME}")
  set_tests_properties("${TEST_NAME}" PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
    TIMEOUT 30
  )
endfunction()

owt_add_webrtc_test(test_sdp_engine test_sdp_engine.cpp)
owt_add_webrtc_test(test_dtls_srtp test_dtls_srtp.cpp)
owt_add_webrtc_test(test_internal_transport test_internal_transport.cpp)
owt_add_webrtc_test(test_webrtc_e2e test_webrtc_e2e.cpp)
owt_add_webrtc_test(test_webrtc_p0 test_webrtc_p0.cpp)
set_tests_properties(test_webrtc_p0 PROPERTIES TIMEOUT 45)
owt_add_webrtc_test(test_webrtc_agent_grpc test_webrtc_agent_grpc.cpp)

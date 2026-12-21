find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

function(owt_add_mcu_test TEST_NAME SRC_FILE)
  add_executable("${TEST_NAME}" "${SRC_FILE}")
  target_link_libraries("${TEST_NAME}" PRIVATE
    owt_audio_agent_lib
    owt_video_agent_lib
    owt_webrtc_agent_lib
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

owt_add_mcu_test(test_audio_mixer test_audio_mixer.cpp)
owt_add_mcu_test(test_video_compositor test_video_compositor.cpp)
owt_add_mcu_test(test_audio_agent_grpc test_audio_agent_grpc.cpp)
owt_add_mcu_test(test_video_agent_grpc test_video_agent_grpc.cpp)
owt_add_mcu_test(test_webrtc_mcu_bridge test_webrtc_mcu_bridge.cpp)

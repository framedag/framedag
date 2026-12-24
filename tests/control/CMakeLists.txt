find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

function(framedag_add_control_test TEST_NAME SRC_FILE)
  add_executable("${TEST_NAME}" "${SRC_FILE}")
  target_link_libraries("${TEST_NAME}" PRIVATE
    framedag_cluster_manager_lib
    framedag_media_hub_lib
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
framedag_add_control_test(test_media_hub test_media_hub.cpp)


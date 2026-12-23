find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

function(framedag_add_core_test TEST_NAME SRC_FILE)
  add_executable("${TEST_NAME}" "${SRC_FILE}")
  target_link_libraries("${TEST_NAME}" PRIVATE ${ARGN} GTest::gtest_main GTest::gtest Threads::Threads)
  add_test(NAME "${TEST_NAME}" COMMAND "${TEST_NAME}")
  set_tests_properties("${TEST_NAME}" PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  )
endfunction()

framedag_add_core_test(test_media_pipeline test_media_pipeline.cpp framedag_base)
framedag_add_core_test(test_video_codecs test_video_codecs.cpp framedag_base)
framedag_add_core_test(test_rtc_adapter test_rtc_adapter.cpp framedag_base)
framedag_add_core_test(test_p1_media_and_metrics test_p1_media_and_metrics.cpp framedag_base ixwebsocket)
framedag_add_core_test(test_protos test_protos.cpp framedag_protos)

find_package(GTest REQUIRED)
find_package(Threads REQUIRED)

function(owt_add_core_test TEST_NAME SRC_FILE)
  add_executable("${TEST_NAME}" "${SRC_FILE}")
  target_link_libraries("${TEST_NAME}" PRIVATE ${ARGN} GTest::gtest_main GTest::gtest Threads::Threads)
  add_test(NAME "${TEST_NAME}" COMMAND "${TEST_NAME}")
  set_tests_properties("${TEST_NAME}" PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  )
endfunction()

owt_add_core_test(test_media_pipeline test_media_pipeline.cpp owt_base)
owt_add_core_test(test_video_codecs test_video_codecs.cpp owt_base)
owt_add_core_test(test_rtc_adapter test_rtc_adapter.cpp owt_base)
owt_add_core_test(test_p1_media_and_metrics test_p1_media_and_metrics.cpp owt_base ixwebsocket)
owt_add_core_test(test_protos test_protos.cpp owt_protos)

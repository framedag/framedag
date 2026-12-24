find_package(GTest REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(nlohmann_json 3 REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)

add_executable(test_recording_agent test_recording_agent.cpp)
target_link_libraries(test_recording_agent PRIVATE
  framedag_recording_agent_lib
  framedag_media_hub_lib
  framedag_base
  PkgConfig::FFMPEG
  nlohmann_json::nlohmann_json
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_recording_agent COMMAND test_recording_agent)
set_tests_properties(test_recording_agent PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

add_executable(test_cascading test_cascading.cpp)
target_link_libraries(test_cascading PRIVATE
  framedag_media_hub_lib
  framedag_base
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_cascading COMMAND test_cascading)
set_tests_properties(test_cascading PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

add_executable(test_sip_gateway test_sip_gateway.cpp)
target_link_libraries(test_sip_gateway PRIVATE
  framedag_sip_gateway_lib
  framedag_base
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_sip_gateway COMMAND test_sip_gateway)
set_tests_properties(test_sip_gateway PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

find_package(GTest REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(nlohmann_json 3 REQUIRED)
find_package(Boost REQUIRED COMPONENTS system)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)

add_executable(test_recording_agent test_recording_agent.cpp)
target_link_libraries(test_recording_agent PRIVATE
  owt_recording_agent_lib
  owt_conference_agent_lib
  owt_base
  PkgConfig::FFMPEG
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_recording_agent COMMAND test_recording_agent)
set_tests_properties(test_recording_agent PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

add_executable(test_streaming_and_whip_whep test_streaming_and_whip_whep.cpp)
target_link_libraries(test_streaming_and_whip_whep PRIVATE
  owt_streaming_agent_lib
  owt_portal_lib
  owt_management_api_lib
  owt_conference_agent_lib
  owt_cluster_manager_lib
  owt_webrtc_agent_lib
  owt_audio_agent_lib
  owt_video_agent_lib
  owt_base
  PkgConfig::FFMPEG
  Boost::system
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_streaming_and_whip_whep COMMAND test_streaming_and_whip_whep)
set_tests_properties(test_streaming_and_whip_whep PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

add_executable(test_cascading test_cascading.cpp)
target_link_libraries(test_cascading PRIVATE
  owt_conference_agent_lib
  owt_base
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_cascading COMMAND test_cascading)
set_tests_properties(test_cascading PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

add_executable(test_analytics_agent test_analytics_agent.cpp)
target_link_libraries(test_analytics_agent PRIVATE
  owt_analytics_agent_lib
  owt_audio_agent_lib
  owt_base
  nlohmann_json::nlohmann_json
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_analytics_agent COMMAND test_analytics_agent)
set_tests_properties(test_analytics_agent PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

add_executable(test_sip_gateway test_sip_gateway.cpp)
target_link_libraries(test_sip_gateway PRIVATE
  owt_sip_gateway_lib
  owt_base
  Boost::system
  GTest::gtest_main
  GTest::gtest
  Threads::Threads
)
add_test(NAME test_sip_gateway COMMAND test_sip_gateway)
set_tests_properties(test_sip_gateway PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/source/core/rtc_adapter"
  TIMEOUT 30
)

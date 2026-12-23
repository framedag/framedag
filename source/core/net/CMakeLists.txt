add_library(owt_net STATIC
  NetHttp.cpp
  CrowBridge.cpp
)

target_include_directories(owt_net
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_net
  PUBLIC
    owt_crow
)

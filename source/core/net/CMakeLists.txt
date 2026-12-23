add_library(framedag_net STATIC
  NetHttp.cpp
  CrowBridge.cpp
)

target_include_directories(framedag_net
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_net
  PUBLIC
    framedag_crow
)

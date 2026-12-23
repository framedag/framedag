find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SPDLOG REQUIRED IMPORTED_TARGET spdlog)

add_library(framedag_common STATIC
  IOService.cpp
  JobTimer.cpp
  Metrics.cpp
)

target_include_directories(framedag_common
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(framedag_common
  PUBLIC
    PkgConfig::SPDLOG
    framedag_asio
    framedag_crow
    Threads::Threads
)

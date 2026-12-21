find_package(Threads REQUIRED)
find_package(Boost REQUIRED COMPONENTS system)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SPDLOG REQUIRED IMPORTED_TARGET spdlog)

add_library(owt_common STATIC
  IOService.cpp
  JobTimer.cpp
  Metrics.cpp
)

target_include_directories(owt_common
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(owt_common
  PUBLIC
    PkgConfig::SPDLOG
    Boost::system
    Boost::headers
    Threads::Threads
)

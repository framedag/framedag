find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)

# Standalone Asio (header-only, pinned in third_party/asio).
add_library(owt_asio INTERFACE)
target_include_directories(owt_asio INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/asio/include")
target_compile_definitions(owt_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED)
target_link_libraries(owt_asio INTERFACE Threads::Threads)

# Crow HTTP/WebSocket framework (header-only, pinned in third_party/crow).
add_library(owt_crow INTERFACE)
target_include_directories(owt_crow INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/crow/include")
target_compile_definitions(owt_crow INTERFACE CROW_ENABLE_SSL CROW_ENFORCE_WS_SPEC)
target_link_libraries(owt_crow INTERFACE owt_asio OpenSSL::SSL OpenSSL::Crypto Threads::Threads)

# IXWebSocket: HTTP client used by auth/portal, and independent WebSocket client for tests.
set(USE_TLS ON CACHE BOOL "" FORCE)
set(USE_ZLIB OFF CACHE BOOL "" FORCE)
set(USE_ASYNC_DNS ON CACHE BOOL "" FORCE)
set(BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(IXWEBSOCKET_INSTALL OFF CACHE BOOL "" FORCE)
set(IXWEBSOCKET_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
add_subdirectory(ixwebsocket EXCLUDE_FROM_ALL)

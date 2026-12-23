# Finds unpacked Shiguredo WebRTC M161 prebuilt package and its ABI toolchain.
# Expected layout under FRAMEDAG_WEBRTC_DIR (populated by scripts/fetch_webrtc.sh):
#   include/
#   lib/libwebrtc.a
#   libcxx/include/__config_site
#   toolchain.cmake

if(DEFINED FRAMEDAG_WEBRTC_DIR AND EXISTS "${FRAMEDAG_WEBRTC_DIR}/toolchain.cmake")
  include("${FRAMEDAG_WEBRTC_DIR}/toolchain.cmake")
endif()

find_path(WebRTC_INCLUDE_DIR
  NAMES api/peer_connection_interface.h
  PATHS "${FRAMEDAG_WEBRTC_DIR}/include"
  NO_DEFAULT_PATH
)

find_library(WebRTC_LIBRARY
  NAMES webrtc
  PATHS "${FRAMEDAG_WEBRTC_DIR}/lib"
  NO_DEFAULT_PATH
)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(WebRTC
  REQUIRED_VARS WebRTC_LIBRARY WebRTC_INCLUDE_DIR
)

mark_as_advanced(WebRTC_INCLUDE_DIR WebRTC_LIBRARY)

if(WebRTC_FOUND AND NOT TARGET WebRTC::webrtc)
  add_library(WebRTC::webrtc STATIC IMPORTED)
  set_target_properties(WebRTC::webrtc PROPERTIES
    IMPORTED_LOCATION "${WebRTC_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES
      "${WebRTC_INCLUDE_DIR};${WebRTC_INCLUDE_DIR}/third_party/abseil-cpp;${WebRTC_INCLUDE_DIR}/third_party/boringssl/src/include;${WebRTC_INCLUDE_DIR}/third_party/libyuv/include;${WebRTC_INCLUDE_DIR}/third_party/zlib"
  )
endif()

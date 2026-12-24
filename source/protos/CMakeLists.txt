find_package(PkgConfig REQUIRED)
pkg_check_modules(PROTOBUF REQUIRED IMPORTED_TARGET protobuf)
pkg_check_modules(GRPC REQUIRED IMPORTED_TARGET grpc++)

find_program(PROTOC_EXECUTABLE protoc REQUIRED)
find_program(GRPC_CPP_PLUGIN grpc_cpp_plugin REQUIRED)

set(FRAMEDAG_CORE_PROTOS
  format.proto
  internal.proto
  node_manager.proto
  access_agent.proto
  process_agent.proto
  cluster_manager.proto
  conference_agent.proto
  webrtc_agent.proto
  audio_agent.proto
  video_agent.proto
  recording_agent.proto
  streaming_agent.proto
  analytics_agent.proto
  sip_gateway.proto
  platform_agent.proto
)

set(FRAMEDAG_PROTO_SRCS "")
set(FRAMEDAG_PROTO_HDRS "")

foreach(PROTO_FILE IN LISTS FRAMEDAG_CORE_PROTOS)
  get_filename_component(PROTO_NAME "${PROTO_FILE}" NAME_WE)
  set(PROTO_PATH "${CMAKE_CURRENT_SOURCE_DIR}/${PROTO_FILE}")
  set(PB_CC "${CMAKE_CURRENT_BINARY_DIR}/${PROTO_NAME}.pb.cc")
  set(PB_H "${CMAKE_CURRENT_BINARY_DIR}/${PROTO_NAME}.pb.h")
  set(GRPC_CC "${CMAKE_CURRENT_BINARY_DIR}/${PROTO_NAME}.grpc.pb.cc")
  set(GRPC_H "${CMAKE_CURRENT_BINARY_DIR}/${PROTO_NAME}.grpc.pb.h")

  add_custom_command(
    OUTPUT "${PB_CC}" "${PB_H}" "${GRPC_CC}" "${GRPC_H}"
    COMMAND "${PROTOC_EXECUTABLE}"
      "--proto_path=${CMAKE_CURRENT_SOURCE_DIR}"
      "--cpp_out=${CMAKE_CURRENT_BINARY_DIR}"
      "--grpc_out=${CMAKE_CURRENT_BINARY_DIR}"
      "--experimental_allow_proto3_optional"
      "--plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN}"
      "${PROTO_PATH}"
    DEPENDS "${PROTO_PATH}"
    COMMENT "Generating C++20 protobuf/gRPC sources for ${PROTO_FILE}"
    VERBATIM
  )

  list(APPEND FRAMEDAG_PROTO_SRCS "${PB_CC}" "${GRPC_CC}")
  list(APPEND FRAMEDAG_PROTO_HDRS "${PB_H}" "${GRPC_H}")
endforeach()

add_library(framedag_protos STATIC ${FRAMEDAG_PROTO_SRCS} ${FRAMEDAG_PROTO_HDRS})
target_include_directories(framedag_protos
  PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}"
)
target_link_libraries(framedag_protos
  PUBLIC
    PkgConfig::GRPC
    PkgConfig::PROTOBUF
)
target_compile_options(framedag_protos PRIVATE -Wno-deprecated-declarations)

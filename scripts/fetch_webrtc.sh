#!/usr/bin/env bash
# Copyright (C) <2026> FrameDAG
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WEBRTC_TAG="${WEBRTC_TAG:-m161.8219.0.0}"
WEBRTC_ARCHIVE="webrtc.ubuntu-24.04_x86_64.tar.gz"
WEBRTC_URL="https://github.com/shiguredo-webrtc-build/webrtc-build/releases/download/${WEBRTC_TAG}/${WEBRTC_ARCHIVE}"
DEST_DIR="${FRAMEDAG_WEBRTC_DIR:-${ROOT_DIR}/third_party/webrtc-m161}"
MARKER_FILE="${DEST_DIR}/toolchain.cmake"

mkdir -p "${DEST_DIR}"

read_version_var() {
  local key="$1"
  local versions_file="${DEST_DIR}/VERSIONS"
  grep -E "^${key}=" "${versions_file}" | head -n 1 | cut -d'=' -f2- | tr -d '\r'
}

clone_shallow_commit() {
  local url="$1"
  local commit="$2"
  local target_dir="$3"
  if [[ -d "${target_dir}/.git" ]]; then
    local current_commit
    current_commit="$(git -C "${target_dir}" rev-parse HEAD 2>/dev/null || true)"
    if [[ "${current_commit}" == "${commit}" ]]; then
      echo "[fetch_webrtc] ${target_dir} already at ${commit}"
      return 0
    fi
    rm -rf "${target_dir}"
  fi
  mkdir -p "${target_dir}"
  git -C "${target_dir}" init -q
  git -C "${target_dir}" remote add origin "${url}"
  git -C "${target_dir}" fetch --depth 1 origin "${commit}"
  git -C "${target_dir}" checkout -q FETCH_HEAD
}

if [[ ! -s "${DEST_DIR}/lib/libwebrtc.a" || ! -f "${DEST_DIR}/VERSIONS" ]]; then
  echo "[fetch_webrtc] Downloading ${WEBRTC_URL} ..."
  tmp_tar="${DEST_DIR}/${WEBRTC_ARCHIVE}"
  curl -fL --retry 3 -o "${tmp_tar}" "${WEBRTC_URL}"
  echo "[fetch_webrtc] Extracting to ${DEST_DIR} ..."
  tar -xzf "${tmp_tar}" --strip-components=1 -C "${DEST_DIR}"
  rm -f "${tmp_tar}"
else
  echo "[fetch_webrtc] libwebrtc.a already present in ${DEST_DIR}"
fi

if [[ ! -f "${DEST_DIR}/VERSIONS" ]]; then
  echo "[fetch_webrtc] ERROR: Missing ${DEST_DIR}/VERSIONS" >&2
  exit 1
fi

LIBCXX_URL="$(read_version_var WEBRTC_SRC_THIRD_PARTY_LIBCXX_SRC_URL)"
LIBCXX_COMMIT="$(read_version_var WEBRTC_SRC_THIRD_PARTY_LIBCXX_SRC_COMMIT)"
BUILDTOOLS_URL="$(read_version_var WEBRTC_SRC_BUILDTOOLS_URL)"
BUILDTOOLS_COMMIT="$(read_version_var WEBRTC_SRC_BUILDTOOLS_COMMIT)"
TOOLS_URL="$(read_version_var WEBRTC_SRC_TOOLS_URL)"
TOOLS_COMMIT="$(read_version_var WEBRTC_SRC_TOOLS_COMMIT)"

echo "[fetch_webrtc] LIBCXX: ${LIBCXX_URL} @ ${LIBCXX_COMMIT}"
echo "[fetch_webrtc] BUILDTOOLS: ${BUILDTOOLS_URL} @ ${BUILDTOOLS_COMMIT}"
echo "[fetch_webrtc] TOOLS: ${TOOLS_URL} @ ${TOOLS_COMMIT}"

if [[ ! -f "${DEST_DIR}/libcxx/include/__config_site" ]]; then
  if [[ -n "${LIBCXX_URL}" && -n "${LIBCXX_COMMIT}" ]]; then
    echo "[fetch_webrtc] Fetching matching libc++ headers..."
    clone_shallow_commit "${LIBCXX_URL}" "${LIBCXX_COMMIT}" "${DEST_DIR}/libcxx"
  fi
  if [[ -n "${BUILDTOOLS_URL}" && -n "${BUILDTOOLS_COMMIT}" ]]; then
    echo "[fetch_webrtc] Fetching matching buildtools..."
    clone_shallow_commit "${BUILDTOOLS_URL}" "${BUILDTOOLS_COMMIT}" "${DEST_DIR}/buildtools"
  fi
  if [[ -f "${DEST_DIR}/buildtools/third_party/libc++/__config_site" ]]; then
    cp -f "${DEST_DIR}/buildtools/third_party/libc++/__config_site" "${DEST_DIR}/libcxx/include/__config_site"
  fi
  if [[ -f "${DEST_DIR}/buildtools/third_party/libc++/__assertion_handler" ]]; then
    cp -f "${DEST_DIR}/buildtools/third_party/libc++/__assertion_handler" "${DEST_DIR}/libcxx/include/__assertion_handler"
  fi
else
  echo "[fetch_webrtc] libc++ headers already configured in ${DEST_DIR}/libcxx/include"
fi

probe_compiler() {
  local cxx="$1"
  local tmp_cc
  local tmp_o
  tmp_cc="$(mktemp /tmp/webrtc_probe_XXXXXX.cc)"
  tmp_o="$(mktemp /tmp/webrtc_probe_XXXXXX.o)"
  cat > "${tmp_cc}" << 'EOF'
#include <string>
#include <memory>
#include <api/environment/environment_factory.h>
int probe_fn() {
  std::string s = "framedag";
  auto env = webrtc::CreateEnvironment();
  (void)env;
  return static_cast<int>(s.size());
}
EOF
  local status=0
  "${cxx}" -std=c++20 -fPIC -nostdinc++ \
    -isystem "${DEST_DIR}/libcxx/include" \
    -I"${DEST_DIR}/include" \
    -I"${DEST_DIR}/include/third_party/abseil-cpp" \
    -I"${DEST_DIR}/include/third_party/boringssl/src/include" \
    -I"${DEST_DIR}/include/third_party/libyuv/include" \
    -I"${DEST_DIR}/include/third_party/zlib" \
    -DWEBRTC_POSIX -DWEBRTC_LINUX -DRTC_ENABLE_H265 \
    -D_LIBCPP_ABI_NAMESPACE=Cr -D_LIBCPP_ABI_VERSION=2 \
    -D_LIBCPP_DISABLE_AVAILABILITY \
    -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE \
    -c "${tmp_cc}" -o "${tmp_o}" || status=$?
  rm -f "${tmp_cc}" "${tmp_o}"
  return ${status}
}

SELECTED_CC=""
SELECTED_CXX=""
SELECTED_LLD=""

if command -v clang++-20 >/dev/null 2>&1; then
  echo "[fetch_webrtc] Probing system clang++-20 ..."
  if probe_compiler clang++-20; then
    SELECTED_CC="$(command -v clang-20)"
    SELECTED_CXX="$(command -v clang++-20)"
    SELECTED_LLD="$(command -v lld-20 || command -v ld.lld || true)"
    echo "[fetch_webrtc] System clang++-20 works with WebRTC ${WEBRTC_TAG} libc++!"
  else
    echo "[fetch_webrtc] System clang++-20 failed probe; will fetch Chromium's matching Clang."
  fi
fi

if [[ -z "${SELECTED_CXX}" ]]; then
  CHROMIUM_CLANG="${DEST_DIR}/clang/bin/clang++"
  if [[ ! -x "${CHROMIUM_CLANG}" ]]; then
    if [[ -z "${TOOLS_URL}" || -z "${TOOLS_COMMIT}" ]]; then
      echo "[fetch_webrtc] ERROR: TOOLS_URL/TOOLS_COMMIT missing from VERSIONS" >&2
      exit 1
    fi
    echo "[fetch_webrtc] Fetching Chromium tools @ ${TOOLS_COMMIT} ..."
    clone_shallow_commit "${TOOLS_URL}" "${TOOLS_COMMIT}" "${DEST_DIR}/tools"
    echo "[fetch_webrtc] Running clang/scripts/update.py ..."
    python3 "${DEST_DIR}/tools/clang/scripts/update.py" --output-dir "${DEST_DIR}/clang"
  fi
  echo "[fetch_webrtc] Probing Chromium clang++ ..."
  probe_compiler "${CHROMIUM_CLANG}"
  SELECTED_CC="${DEST_DIR}/clang/bin/clang"
  SELECTED_CXX="${CHROMIUM_CLANG}"
  SELECTED_LLD="${DEST_DIR}/clang/bin/ld.lld"
  echo "[fetch_webrtc] Chromium clang++ verified!"
fi

cat > "${MARKER_FILE}" << EOF
# Auto-generated by scripts/fetch_webrtc.sh
set(FRAMEDAG_WEBRTC_C_COMPILER "${SELECTED_CC}" CACHE FILEPATH "Clang C compiler for WebRTC ABI boundary")
set(FRAMEDAG_WEBRTC_CXX_COMPILER "${SELECTED_CXX}" CACHE FILEPATH "Clang C++ compiler for WebRTC ABI boundary")
set(FRAMEDAG_WEBRTC_LLD "${SELECTED_LLD}" CACHE FILEPATH "lld linker for WebRTC ABI boundary")
set(FRAMEDAG_WEBRTC_LIBCXX_INCLUDE_DIR "${DEST_DIR}/libcxx/include" CACHE PATH "Chromium libc++ include directory")
EOF

echo "[fetch_webrtc] Done! Toolchain written to ${MARKER_FILE}"
echo "[fetch_webrtc] CC=${SELECTED_CC}"
echo "[fetch_webrtc] CXX=${SELECTED_CXX}"
echo "[fetch_webrtc] LLD=${SELECTED_LLD}"

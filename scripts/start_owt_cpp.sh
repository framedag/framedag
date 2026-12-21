#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

BUILD_DIR="${OWT_BUILD_DIR:-${ROOT_DIR}/build}"
PID_DIR="${OWT_PID_DIR:-/tmp/owt-cpp20}"
LOG_DIR="${OWT_LOG_DIR:-/tmp/owt-cpp20/logs}"
IP="${OWT_IP:-127.0.0.1}"

CM_PORT="${OWT_CLUSTER_PORT:-10080}"
WEBRTC_PORT="${OWT_WEBRTC_PORT:-50051}"
AUDIO_PORT="${OWT_AUDIO_PORT:-50052}"
VIDEO_PORT="${OWT_VIDEO_PORT:-50053}"
CONF_PORT="${OWT_CONF_PORT:-50054}"
MGMT_PORT="${OWT_MGMT_PORT:-3000}"
PORTAL_PORT="${OWT_PORTAL_PORT:-8080}"
DB_PATH="${OWT_DB_PATH:-${PID_DIR}/owt_management.db}"

if [[ -n "${OWT_BIN_DIR:-}" ]]; then
  BIN_CM="${OWT_BIN_DIR}/owt_cluster_manager"
  BIN_WEBRTC="${OWT_BIN_DIR}/owt_webrtc_agent"
  BIN_AUDIO="${OWT_BIN_DIR}/owt_audio_agent"
  BIN_VIDEO="${OWT_BIN_DIR}/owt_video_agent"
  BIN_CONF="${OWT_BIN_DIR}/owt_conference_agent"
  BIN_MGMT="${OWT_BIN_DIR}/owt_management_api"
  BIN_PORTAL="${OWT_BIN_DIR}/owt_portal"
  export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-/opt/owt/lib}"
else
  BIN_CM="${BUILD_DIR}/source/cluster_manager/cpp/owt_cluster_manager"
  BIN_WEBRTC="${BUILD_DIR}/source/agent/webrtc/cpp/owt_webrtc_agent"
  BIN_AUDIO="${BUILD_DIR}/source/agent/audio/cpp/owt_audio_agent"
  BIN_VIDEO="${BUILD_DIR}/source/agent/video/cpp/owt_video_agent"
  BIN_CONF="${BUILD_DIR}/source/agent/conference/cpp/owt_conference_agent"
  BIN_MGMT="${BUILD_DIR}/source/management_api/cpp/owt_management_api"
  BIN_PORTAL="${BUILD_DIR}/source/portal/cpp/owt_portal"
  export LD_LIBRARY_PATH="${BUILD_DIR}/source/core/rtc_adapter${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
fi

SERVICES=(cluster_manager webrtc_agent audio_agent video_agent conference_agent management_api portal)

start_one() {
  local name="$1"
  shift
  local pid_file="${PID_DIR}/${name}.pid"
  if [[ -f "${pid_file}" ]] && kill -0 "$(cat "${pid_file}")" 2>/dev/null; then
    echo "${name} already running (pid $(cat "${pid_file}"))"
    return 0
  fi
  echo "Starting ${name}..."
  nohup "$@" >"${LOG_DIR}/${name}.log" 2>&1 &
  echo $! >"${pid_file}"
}

cmd_start() {
  mkdir -p "${PID_DIR}" "${LOG_DIR}"
  start_one cluster_manager "${BIN_CM}" --ip "${IP}" --grpc-port "${CM_PORT}"
  sleep 0.3
  start_one webrtc_agent "${BIN_WEBRTC}" --ip "${IP}" --grpc-port "${WEBRTC_PORT}"
  start_one audio_agent "${BIN_AUDIO}" --ip "${IP}" --grpc-port "${AUDIO_PORT}"
  start_one video_agent "${BIN_VIDEO}" --ip "${IP}" --grpc-port "${VIDEO_PORT}"
  start_one conference_agent "${BIN_CONF}" --ip "${IP}" --grpc-port "${CONF_PORT}" \
    --cluster "${IP}:${CM_PORT}" \
    --webrtc "${IP}:${WEBRTC_PORT}" \
    --audio "${IP}:${AUDIO_PORT}" \
    --video "${IP}:${VIDEO_PORT}"
  start_one management_api "${BIN_MGMT}" --ip "${IP}" --port "${MGMT_PORT}" \
    --db "${DB_PATH}" \
    --cluster "${IP}:${CM_PORT}" \
    --conference "${IP}:${CONF_PORT}" \
    --portal "${IP}:${PORTAL_PORT}"
  start_one portal "${BIN_PORTAL}" --ip "${IP}" --port "${PORTAL_PORT}" \
    --cluster "${IP}:${CM_PORT}" \
    --conference "${IP}:${CONF_PORT}" \
    --management-api "${IP}:${MGMT_PORT}"
  echo "All 7 OWT C++20 services started. Logs: ${LOG_DIR}"
}

cmd_stop() {
  local idx
  for ((idx=${#SERVICES[@]}-1; idx>=0; idx--)); do
    local name="${SERVICES[$idx]}"
    local pid_file="${PID_DIR}/${name}.pid"
    if [[ -f "${pid_file}" ]]; then
      local pid
      pid="$(cat "${pid_file}")"
      if kill -0 "${pid}" 2>/dev/null; then
        echo "Stopping ${name} (pid ${pid})..."
        kill "${pid}" 2>/dev/null || true
      fi
      rm -f "${pid_file}"
    fi
  done
  echo "All OWT C++20 services stopped."
}

cmd_status() {
  local name
  for name in "${SERVICES[@]}"; do
    local pid_file="${PID_DIR}/${name}.pid"
    if [[ -f "${pid_file}" ]] && kill -0 "$(cat "${pid_file}")" 2>/dev/null; then
      echo "${name}: running (pid $(cat "${pid_file}"))"
    else
      echo "${name}: stopped"
    fi
  done
}

case "${1:-start}" in
  start) cmd_start ;;
  stop) cmd_stop ;;
  restart) cmd_stop; sleep 0.5; cmd_start ;;
  status) cmd_status ;;
  *)
    echo "Usage: $0 {start|stop|restart|status}"
    exit 1
    ;;
esac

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
RECORDING_PORT="${OWT_RECORDING_PORT:-50055}"
STREAMING_PORT="${OWT_STREAMING_PORT:-50056}"
ANALYTICS_PORT="${OWT_ANALYTICS_PORT:-50057}"
SIP_PORT="${OWT_SIP_GRPC_PORT:-50058}"
SIP_UDP_PORT="${OWT_SIP_UDP_PORT:-5060}"
MGMT_PORT="${OWT_MGMT_PORT:-3000}"
PORTAL_PORT="${OWT_PORTAL_PORT:-8080}"
DB_PATH="${OWT_DB_PATH:-${PID_DIR}/owt_management.db}"
REC_DIR="${OWT_RECORDING_DIR:-${PID_DIR}/recordings}"

TLS_CERT="${OWT_TLS_CERT:-}"
TLS_KEY="${OWT_TLS_KEY:-}"
DEMO_DIR="${OWT_DEMO_DIR:-}"
if [[ -z "${DEMO_DIR}" && -d "${ROOT_DIR}/demo" ]]; then
  DEMO_DIR="${ROOT_DIR}/demo"
fi

STUN_SERVER="${OWT_STUN_SERVER:-}"
STUN_PORT="${OWT_STUN_PORT:-}"
TURN_SERVER="${OWT_TURN_SERVER:-}"
TURN_PORT="${OWT_TURN_PORT:-}"
TURN_USER="${OWT_TURN_USER:-}"
TURN_PASS="${OWT_TURN_PASS:-}"
TURN_TRANSPORT="${OWT_TURN_TRANSPORT:-udp}"

if [[ -n "${OWT_BIN_DIR:-}" ]]; then
  BIN_CM="${OWT_BIN_DIR}/owt_cluster_manager"
  BIN_WEBRTC="${OWT_BIN_DIR}/owt_webrtc_agent"
  BIN_AUDIO="${OWT_BIN_DIR}/owt_audio_agent"
  BIN_VIDEO="${OWT_BIN_DIR}/owt_video_agent"
  BIN_REC="${OWT_BIN_DIR}/owt_recording_agent"
  BIN_STREAM="${OWT_BIN_DIR}/owt_streaming_agent"
  BIN_ANALYTICS="${OWT_BIN_DIR}/owt_analytics_agent"
  BIN_SIP="${OWT_BIN_DIR}/owt_sip_gateway"
  BIN_CONF="${OWT_BIN_DIR}/owt_conference_agent"
  BIN_MGMT="${OWT_BIN_DIR}/owt_management_api"
  BIN_PORTAL="${OWT_BIN_DIR}/owt_portal"
  export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-/opt/owt/lib}"
else
  BIN_CM="${BUILD_DIR}/source/cluster_manager/cpp/owt_cluster_manager"
  BIN_WEBRTC="${BUILD_DIR}/source/agent/webrtc/cpp/owt_webrtc_agent"
  BIN_AUDIO="${BUILD_DIR}/source/agent/audio/cpp/owt_audio_agent"
  BIN_VIDEO="${BUILD_DIR}/source/agent/video/cpp/owt_video_agent"
  BIN_REC="${BUILD_DIR}/source/agent/recording/cpp/owt_recording_agent"
  BIN_STREAM="${BUILD_DIR}/source/agent/streaming/cpp/owt_streaming_agent"
  BIN_ANALYTICS="${BUILD_DIR}/source/agent/analytics/cpp/owt_analytics_agent"
  BIN_SIP="${BUILD_DIR}/source/agent/sip/cpp/owt_sip_gateway"
  BIN_CONF="${BUILD_DIR}/source/agent/conference/cpp/owt_conference_agent"
  BIN_MGMT="${BUILD_DIR}/source/management_api/cpp/owt_management_api"
  BIN_PORTAL="${BUILD_DIR}/source/portal/cpp/owt_portal"
  export LD_LIBRARY_PATH="${BUILD_DIR}/source/core/rtc_adapter${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
fi

SERVICES=(cluster_manager webrtc_agent audio_agent video_agent recording_agent streaming_agent analytics_agent sip_gateway conference_agent management_api portal)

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
  mkdir -p "${PID_DIR}" "${LOG_DIR}" "${REC_DIR}"

  local internal_token="${OWT_INTERNAL_TOKEN:-}"
  if [[ -z "${internal_token}" ]]; then
    local token_file="${PID_DIR}/internal.token"
    if [[ -s "${token_file}" ]]; then
      internal_token="$(cat "${token_file}")"
    else
      internal_token="$(openssl rand -hex 24)"
      printf '%s' "${internal_token}" > "${token_file}"
      chmod 600 "${token_file}"
    fi
  fi
  export OWT_INTERNAL_TOKEN="${internal_token}"

  local webrtc_args=(
    --ip "${IP}" --grpc-port "${WEBRTC_PORT}"
    --cluster "${IP}:${CM_PORT}" --worker-id "webrtc-1"
  )
  if [[ -n "${STUN_SERVER}" && -n "${STUN_PORT}" ]]; then
    webrtc_args+=(--stun-server "${STUN_SERVER}" --stun-port "${STUN_PORT}")
  fi
  if [[ -n "${TURN_SERVER}" && -n "${TURN_PORT}" ]]; then
    webrtc_args+=(--turn-server "${TURN_SERVER}" --turn-port "${TURN_PORT}" --turn-transport "${TURN_TRANSPORT}")
    if [[ -n "${TURN_USER}" ]]; then
      webrtc_args+=(--turn-user "${TURN_USER}")
    fi
    if [[ -n "${TURN_PASS}" ]]; then
      webrtc_args+=(--turn-pass "${TURN_PASS}")
    fi
  fi

  local mgmt_args=(
    --ip "${IP}" --port "${MGMT_PORT}"
    --db "${DB_PATH}"
    --cluster "${IP}:${CM_PORT}"
    --conference "${IP}:${CONF_PORT}"
    --portal "${IP}:${PORTAL_PORT}"
    --internal-token "${internal_token}"
  )
  local portal_args=(
    --ip "${IP}" --port "${PORTAL_PORT}"
    --cluster "${IP}:${CM_PORT}"
    --conference "${IP}:${CONF_PORT}"
    --management-api "${IP}:${MGMT_PORT}"
    --internal-token "${internal_token}"
  )
  if [[ -n "${TLS_CERT}" && -n "${TLS_KEY}" ]]; then
    mgmt_args+=(--tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}")
    portal_args+=(--tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}" --management-api-tls)
  fi
  if [[ -n "${DEMO_DIR}" ]]; then
    mgmt_args+=(--demo-dir "${DEMO_DIR}")
  fi

  start_one cluster_manager "${BIN_CM}" --ip "${IP}" --grpc-port "${CM_PORT}"
  sleep 0.3
  start_one webrtc_agent "${BIN_WEBRTC}" "${webrtc_args[@]}"
  start_one audio_agent "${BIN_AUDIO}" --ip "${IP}" --grpc-port "${AUDIO_PORT}" \
    --cluster "${IP}:${CM_PORT}" --worker-id "audio-1"
  start_one video_agent "${BIN_VIDEO}" --ip "${IP}" --grpc-port "${VIDEO_PORT}" \
    --cluster "${IP}:${CM_PORT}" --worker-id "video-1"
  start_one recording_agent "${BIN_REC}" --ip "${IP}" --port "${RECORDING_PORT}" \
    --output-dir "${REC_DIR}" --cluster "${IP}:${CM_PORT}" --worker-id "recording-1"
  start_one streaming_agent "${BIN_STREAM}" --ip "${IP}" --port "${STREAMING_PORT}" \
    --cluster "${IP}:${CM_PORT}" --worker-id "streaming-1"
  start_one analytics_agent "${BIN_ANALYTICS}" --ip "${IP}" --port "${ANALYTICS_PORT}" \
    --cluster "${IP}:${CM_PORT}" --worker-id "analytics-1"
  start_one sip_gateway "${BIN_SIP}" --ip "${IP}" --port "${SIP_PORT}" \
    --sip-ip "${IP}" --sip-port "${SIP_UDP_PORT}" \
    --cluster "${IP}:${CM_PORT}" --worker-id "sip-1"
  start_one conference_agent "${BIN_CONF}" --ip "${IP}" --grpc-port "${CONF_PORT}" \
    --cluster "${IP}:${CM_PORT}" --worker-id "conference-1" \
    --webrtc "${IP}:${WEBRTC_PORT}" \
    --audio "${IP}:${AUDIO_PORT}" \
    --video "${IP}:${VIDEO_PORT}" \
    --recording "${IP}:${RECORDING_PORT}" \
    --streaming "${IP}:${STREAMING_PORT}" \
    --analytics "${IP}:${ANALYTICS_PORT}" \
    --sip "${IP}:${SIP_PORT}"
  start_one management_api "${BIN_MGMT}" "${mgmt_args[@]}"
  start_one portal "${BIN_PORTAL}" "${portal_args[@]}"

  local scheme="http"
  local ws_scheme="ws"
  if [[ -n "${TLS_CERT}" && -n "${TLS_KEY}" ]]; then
    scheme="https"
    ws_scheme="wss"
  fi
  echo "All 11 OWT C++20 services started. Logs: ${LOG_DIR}"
  echo "  Management API: ${scheme}://${IP}:${MGMT_PORT}"
  echo "  Portal WS:      ${ws_scheme}://${IP}:${PORTAL_PORT}"
  echo "  WHIP / WHEP:    ${scheme}://${IP}:${PORTAL_PORT}/whip | /whep"
  echo "  SIP UDP:        ${IP}:${SIP_UDP_PORT}"
  if [[ -n "${DEMO_DIR}" ]]; then
    echo "  Browser Demo:   ${scheme}://${IP}:${MGMT_PORT}/"
  fi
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

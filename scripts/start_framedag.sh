#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

BUILD_DIR="${FRAMEDAG_BUILD_DIR:-${ROOT_DIR}/build}"
PID_DIR="${FRAMEDAG_PID_DIR:-/tmp/framedag-cpp20}"
LOG_DIR="${FRAMEDAG_LOG_DIR:-/tmp/framedag-cpp20/logs}"
IP="${FRAMEDAG_IP:-127.0.0.1}"

CM_PORT="${FRAMEDAG_CLUSTER_PORT:-10080}"
WEBRTC_PORT="${FRAMEDAG_WEBRTC_PORT:-50051}"
AUDIO_PORT="${FRAMEDAG_AUDIO_PORT:-50052}"
VIDEO_PORT="${FRAMEDAG_VIDEO_PORT:-50053}"
MEDIA_HUB_PORT="${FRAMEDAG_MEDIA_HUB_PORT:-50054}"
RECORDING_PORT="${FRAMEDAG_RECORDING_PORT:-50055}"
STREAMING_PORT="${FRAMEDAG_STREAMING_PORT:-50056}"
ANALYTICS_PORT="${FRAMEDAG_ANALYTICS_PORT:-50057}"
SIP_PORT="${FRAMEDAG_SIP_GRPC_PORT:-50058}"
SIP_UDP_PORT="${FRAMEDAG_SIP_UDP_PORT:-5060}"
MGMT_PORT="${FRAMEDAG_MGMT_PORT:-3000}"
PORTAL_PORT="${FRAMEDAG_PORTAL_PORT:-8080}"
DB_PATH="${FRAMEDAG_DB_PATH:-${PID_DIR}/framedag_management.db}"
REC_DIR="${FRAMEDAG_RECORDING_DIR:-${PID_DIR}/recordings}"

TLS_CERT="${FRAMEDAG_TLS_CERT:-}"
TLS_KEY="${FRAMEDAG_TLS_KEY:-}"
DEMO_DIR="${FRAMEDAG_DEMO_DIR:-}"
if [[ -z "${DEMO_DIR}" && -d "${ROOT_DIR}/demo" ]]; then
  DEMO_DIR="${ROOT_DIR}/demo"
fi

STUN_SERVER="${FRAMEDAG_STUN_SERVER:-}"
STUN_PORT="${FRAMEDAG_STUN_PORT:-}"
TURN_SERVER="${FRAMEDAG_TURN_SERVER:-}"
TURN_PORT="${FRAMEDAG_TURN_PORT:-}"
TURN_USER="${FRAMEDAG_TURN_USER:-}"
TURN_PASS="${FRAMEDAG_TURN_PASS:-}"
TURN_TRANSPORT="${FRAMEDAG_TURN_TRANSPORT:-udp}"

if [[ -n "${FRAMEDAG_BIN_DIR:-}" ]]; then
  BIN_CM="${FRAMEDAG_BIN_DIR}/framedag_cluster_manager"
  BIN_WEBRTC="${FRAMEDAG_BIN_DIR}/framedag_webrtc_agent"
  BIN_AUDIO="${FRAMEDAG_BIN_DIR}/framedag_audio_agent"
  BIN_VIDEO="${FRAMEDAG_BIN_DIR}/framedag_video_agent"
  BIN_REC="${FRAMEDAG_BIN_DIR}/framedag_recording_agent"
  BIN_STREAM="${FRAMEDAG_BIN_DIR}/framedag_streaming_agent"
  BIN_ANALYTICS="${FRAMEDAG_BIN_DIR}/framedag_analytics_agent"
  BIN_SIP="${FRAMEDAG_BIN_DIR}/framedag_sip_gateway"
  BIN_MEDIA_HUB="${FRAMEDAG_BIN_DIR}/framedag_media_hub"
  BIN_MGMT="${FRAMEDAG_BIN_DIR}/framedag_management_api"
  BIN_PORTAL="${FRAMEDAG_BIN_DIR}/framedag_portal"
  export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-/opt/framedag/lib}"
else
  BIN_CM="${BUILD_DIR}/source/cluster_manager/cpp/framedag_cluster_manager"
  BIN_WEBRTC="${BUILD_DIR}/source/agent/webrtc/cpp/framedag_webrtc_agent"
  BIN_AUDIO="${BUILD_DIR}/source/agent/audio/cpp/framedag_audio_agent"
  BIN_VIDEO="${BUILD_DIR}/source/agent/video/cpp/framedag_video_agent"
  BIN_REC="${BUILD_DIR}/source/agent/recording/cpp/framedag_recording_agent"
  BIN_STREAM="${BUILD_DIR}/source/agent/streaming/cpp/framedag_streaming_agent"
  BIN_ANALYTICS="${BUILD_DIR}/source/agent/analytics/cpp/framedag_analytics_agent"
  BIN_SIP="${BUILD_DIR}/source/agent/sip/cpp/framedag_sip_gateway"
  BIN_MEDIA_HUB="${BUILD_DIR}/source/agent/media_hub/cpp/framedag_media_hub"
  BIN_MGMT="${BUILD_DIR}/source/management_api/cpp/framedag_management_api"
  BIN_PORTAL="${BUILD_DIR}/source/portal/cpp/framedag_portal"
  export LD_LIBRARY_PATH="${BUILD_DIR}/source/core/rtc_adapter${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
fi

SERVICES=(cluster_manager webrtc_agent audio_agent video_agent recording_agent streaming_agent analytics_agent sip_gateway media_hub management_api portal)
if [[ -n "${FRAMEDAG_PLATFORM_AGENT_BIN:-}" ]]; then
  SERVICES+=(platform_agent)
fi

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

  local internal_token="${FRAMEDAG_INTERNAL_TOKEN:-}"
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
  export FRAMEDAG_INTERNAL_TOKEN="${internal_token}"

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
    --media-hub "${IP}:${MEDIA_HUB_PORT}"
    --portal "${IP}:${PORTAL_PORT}"
    --internal-token "${internal_token}"
  )
  if [[ -n "${FRAMEDAG_BOOTSTRAP_API_KEY:-}" ]]; then
    mgmt_args+=(--bootstrap-api-key "${FRAMEDAG_BOOTSTRAP_API_KEY}")
  fi
  local portal_args=(
    --ip "${IP}" --port "${PORTAL_PORT}"
    --cluster "${IP}:${CM_PORT}"
    --media-hub "${IP}:${MEDIA_HUB_PORT}"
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
  start_one media_hub "${BIN_MEDIA_HUB}" --ip "${IP}" --grpc-port "${MEDIA_HUB_PORT}" \
    --cluster "${IP}:${CM_PORT}" --worker-id "media-hub-1" \
    --webrtc "${IP}:${WEBRTC_PORT}" \
    --audio "${IP}:${AUDIO_PORT}" \
    --video "${IP}:${VIDEO_PORT}" \
    --recording "${IP}:${RECORDING_PORT}" \
    --streaming "${IP}:${STREAMING_PORT}" \
    --analytics "${IP}:${ANALYTICS_PORT}" \
    --sip "${IP}:${SIP_PORT}"
  start_one management_api "${BIN_MGMT}" "${mgmt_args[@]}"
  start_one portal "${BIN_PORTAL}" "${portal_args[@]}"
  if [[ -n "${FRAMEDAG_PLATFORM_AGENT_BIN:-}" ]]; then
    start_one platform_agent "${FRAMEDAG_PLATFORM_AGENT_BIN}" \
      --ip "${IP}" --port "${FRAMEDAG_PLATFORM_AGENT_PORT:-50080}" \
      --worker-id "${FRAMEDAG_PLATFORM_AGENT_ID:-platform-1}" \
      --cluster "${IP}:${CM_PORT}" \
      --control "${FRAMEDAG_PLATFORM_CONTROL:-${IP}:50081}" \
      --plugin-dir "${FRAMEDAG_PLATFORM_PLUGIN_DIR:-${ROOT_DIR}/build/plugins}"
  fi

  local scheme="http"
  local ws_scheme="ws"
  if [[ -n "${TLS_CERT}" && -n "${TLS_KEY}" ]]; then
    scheme="https"
    ws_scheme="wss"
  fi
  echo "All 11 FrameDAG C++20 services started. Logs: ${LOG_DIR}"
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
  echo "All FrameDAG C++20 services stopped."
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

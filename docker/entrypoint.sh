#!/usr/bin/env bash
# Copyright (C) 2026 FrameDAG Platform
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

DATA_DIR="${FRAMEDAG_DATA_DIR:-/data}"
ADMIN_USER="${FRAMEDAG_ADMIN_USER:-admin}"
GENERATED_ADMIN_PASSWORD=0
if [[ -z "${FRAMEDAG_ADMIN_PASSWORD:-}" ]]; then
  ADMIN_PASSWORD="$(openssl rand -hex 12 2>/dev/null || date +%s%N | sha256sum | cut -c1-24)"
  GENERATED_ADMIN_PASSWORD=1
else
  ADMIN_PASSWORD="$FRAMEDAG_ADMIN_PASSWORD"
fi

CP_HTTP_PORT="${FRAMEDAG_HTTP_PORT:-4000}"
CP_GRPC_PORT="${FRAMEDAG_CTRL_GRPC_PORT:-50081}"
WORKER_GRPC_PORT="${FRAMEDAG_WORKER_GRPC_PORT:-50080}"
WORKER_ID="${FRAMEDAG_WORKER_ID:-worker-1}"

mkdir -p "$DATA_DIR"

CP_PID=""
WORKER_PID=""

cleanup() {
  echo "[FrameDAG] Stopping services..."
  if [[ -n "$WORKER_PID" ]]; then kill "$WORKER_PID" 2>/dev/null || true; fi
  if [[ -n "$CP_PID" ]]; then kill "$CP_PID" 2>/dev/null || true; fi
  wait 2>/dev/null || true
}
trap cleanup TERM INT EXIT

/opt/framedag/bin/framedag_control_plane \
  --host 0.0.0.0 \
  --port "$CP_HTTP_PORT" \
  --grpc-host 0.0.0.0 \
  --grpc-port "$CP_GRPC_PORT" \
  --data-dir "$DATA_DIR" \
  --admin-user "$ADMIN_USER" \
  --admin-password "$ADMIN_PASSWORD" &
CP_PID=$!

echo "[FrameDAG] Waiting for control plane health check on 127.0.0.1:${CP_HTTP_PORT}..."
READY=0
for _ in $(seq 1 60); do
  if curl -sf "http://127.0.0.1:${CP_HTTP_PORT}/health" >/dev/null 2>&1; then
    READY=1
    break
  fi
  if ! kill -0 "$CP_PID" 2>/dev/null; then
    echo "[FrameDAG] ERROR: framedag_control_plane exited unexpectedly." >&2
    exit 1
  fi
  sleep 0.5
done

if [[ "$READY" != "1" ]]; then
  echo "[FrameDAG] ERROR: Control plane did not become healthy within 30s." >&2
  exit 1
fi

WORKER_ARGS=(
  --worker-id "$WORKER_ID"
  --ip 127.0.0.1
  --port "$WORKER_GRPC_PORT"
  --plugin-dir /opt/framedag/plugins
  --control "127.0.0.1:${CP_GRPC_PORT}"
)

if [[ -n "${FRAMEDAG_PLUGIN_DIRS:-}" ]]; then
  IFS=':' read -ra EXTRA_PLUGIN_DIRS <<< "$FRAMEDAG_PLUGIN_DIRS"
  for dir in "${EXTRA_PLUGIN_DIRS[@]}"; do
    if [[ -n "$dir" && -d "$dir" ]]; then
      WORKER_ARGS+=(--plugin-dir "$dir")
    fi
  done
fi

/opt/framedag/bin/framedag_worker "${WORKER_ARGS[@]}" &
WORKER_PID=$!

echo "[FrameDAG] Control Plane ready: http://0.0.0.0:${CP_HTTP_PORT} (gRPC :${CP_GRPC_PORT})"
echo "[FrameDAG] Engine Worker ready: 127.0.0.1:${WORKER_GRPC_PORT}"
if [[ "$GENERATED_ADMIN_PASSWORD" == "1" ]]; then
  echo "[FrameDAG] Generated admin password (user: ${ADMIN_USER}): ${ADMIN_PASSWORD}"
  echo "[FrameDAG] Set FRAMEDAG_ADMIN_PASSWORD to use a fixed password."
fi

wait -n "$CP_PID" "$WORKER_PID"
EXIT_CODE=$?
echo "[FrameDAG] A child service exited with code ${EXIT_CODE}; shutting down." >&2
exit "$EXIT_CODE"

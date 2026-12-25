#!/usr/bin/env bash
# Copyright (C) <2026> FrameDAG
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
OUT_DIR="${1:-${ROOT_DIR}/certs}"

mkdir -p "${OUT_DIR}"

openssl req -x509 -newkey rsa:2048 -nodes -days 365 \
  -subj "/CN=localhost" \
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" \
  -keyout "${OUT_DIR}/key.pem" \
  -out "${OUT_DIR}/cert.pem"

chmod 600 "${OUT_DIR}/key.pem"
chmod 644 "${OUT_DIR}/cert.pem"

echo "Generated development TLS certificate and key:"
echo "  cert: ${OUT_DIR}/cert.pem"
echo "  key:  ${OUT_DIR}/key.pem"

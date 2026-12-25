#!/usr/bin/env bash
# Copyright (C) <2026> FrameDAG
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

cd "$(dirname "$0")/.."

if grep -RInE --include='*.cpp' --include='*.cc' --include='*.h' --include='*.hpp' \
    --include='CMakeLists.txt' \
    '#include[[:space:]]*[<"]boost/|find_package[[:space:]]*\([[:space:]]*Boost|Boost::' \
    source tests CMakeLists.txt; then
    echo "Boost usage detected; this repository must remain Boost-free." >&2
    exit 1
fi

echo "No Boost usage detected in source/, tests/, or CMake."

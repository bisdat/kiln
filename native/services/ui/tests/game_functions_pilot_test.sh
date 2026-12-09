#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host test of Phase 2a UI pilot migration onto kiln.gate.functions (ASan+UBSan).
# Build output: $KILN_OUT/ui-host-test (KILN_OUT default native/build).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../../build}/ui-host-test
mkdir -p "$out"
cxx=${CXX:-$(command -v g++ || command -v clang++)}

"$cxx" -std=c++20 -O1 -g -Wall -Wextra -pthread \
    -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I"$here/game_host" \
    -I"$here/stubs" \
    -I"$here/../../../core/abi" \
    -I"$here/../../../core/src" \
    -I"$here/../../../core/src/services" \
    -I"$here/../../../third_party" \
    "$here/game_functions_pilot_test.cpp" \
    "$here/../../../core/src/services/game_functions_core.cpp" \
    -o "$out/game_functions_pilot_test"
timeout 120 "$out/game_functions_pilot_test"

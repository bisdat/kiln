#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Production equip_impl, equip_request_valid and equip_submit with host fakes (ASAN+UBSAN; no game, Windows runtime or Wine).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:?set KILN_OUT}/items-host-tests
mkdir -p "$out"
g++ -std=c++20 -O1 -g -pthread -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -D__fastcall= '-D__try=try' '-D__except(...)=catch(...)' \
    -I"$here/../../content/tests/host" -I"$here/../../../core/abi" -I"$here/../../../core/src" -I"$here/../../../third_party" -ffunction-sections -fdata-sections \
    "$here/equip_in_place_test.cpp" "$here/../../../core/src/services/game_functions_core.cpp" -Wl,--gc-sections -o "$out/equip_in_place_test"
"$out/equip_in_place_test"

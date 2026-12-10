#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.world's program registration over a fake engine table (programs_test.cpp, also in run.sh): owners, quotas, the
# client world's reservations, the raw-layout guard and the tracked writer laid out by each world's type indices
# (0.2.0-dev.32.11, world-writes-slots), under ASan/UBSan. No game needed.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../../build}/world-host-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -pthread -Wall -Wextra -fsanitize=address,undefined -D__fastcall= \
    -I"$here/host" -I"$here/../../../core/abi" -I"$here/../../../core/src" -I"$here/../../../core/src/services" \
    -I"$here/../../../third_party" "$here/programs_test.cpp" "$here/../../../core/src/services/game_functions_core.cpp" \
    -o "$out/programs_test"
"$out/programs_test"

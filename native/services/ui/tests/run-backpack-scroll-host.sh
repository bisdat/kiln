#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/ui-host-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined '-D__declspec(x)=' \
    -I"$here/scroll_host" -I"$here/stubs" -I"$here/../../../core/abi" -I"$here/../../../core/src" -I"$here/../../../third_party" \
    "$here/backpack_scroll_host_test.cpp" "$here/../../../core/src/services/game_functions_core.cpp" -o "$out/backpack_scroll_host_test"
"$out/backpack_scroll_host_test"

#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# ThreadSanitizer run of character flight's look and ranged weapon hooks (flight_pose_hook_test.cpp; flight_pose.cpp,
# since 0.2.0-dev.32.37): the hooks run on the game's program threads, and two threads' passes must keep their own
# state-to-mode answers. Any race report fails it (halt_on_error). Build output: $KILN_OUT/rules-tsan.
#   native/services/rules/test-flight-pose-tsan.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../build}/rules-tsan
mkdir -p "$out"
cxx=${CXX:-$(command -v clang++ || command -v g++)}
flags=(-std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -pthread -fsanitize=thread)
"$cxx" "${flags[@]}" -I"$here/../../core/abi" -I"$here/../../core/src" -I"$here/../../third_party" \
    -c "$here/../../core/src/services/game_functions_core.cpp" -o "$out/game_functions_core.o"
"$cxx" "${flags[@]}" -I"$here/tests/stubs" -I"$here/../../core/abi" -I"$here/../../core/src" \
    -o "$out/flight_pose_hook_test" "$here/flight_pose_hook_test.cpp" "$out/game_functions_core.o"
TSAN_OPTIONS="halt_on_error=1 second_deadlock_stack=1 ${TSAN_OPTIONS:-}" "$out/flight_pose_hook_test"

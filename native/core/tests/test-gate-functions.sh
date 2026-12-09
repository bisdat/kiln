#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host test of kiln.gate.functions portable core multiplexer (src/services/game_functions_core.cpp),
# generated typed bindings (abi/game_functions.g.h), and compat_overlaps.cpp gameFunction propagation,
# run under both ASan+UBSan and TSan. Build output: $KILN_OUT/core-tests.
#   native/core/tests/test-gate-functions.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../build}/core-tests
mkdir -p "$out"
cxx=${CXX:-$(command -v clang++ || command -v g++)}
srcs=(
    "$here/gate_functions_test.cpp"
    "$here/../src/services/game_functions_core.cpp"
    "$here/../src/compat_overlaps.cpp"
)
inc=(
    -I"$here/../abi"
    -I"$here/../src"
    -I"$here/../../third_party"
)

echo "== gate-functions-test (ASan + UBSan)"
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "${inc[@]}" -o "$out/gate_functions_test_asan" "${srcs[@]}"
"$out/gate_functions_test_asan"

echo "== gate-functions-test (TSan)"
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread \
    "${inc[@]}" -o "$out/gate_functions_test_tsan" "${srcs[@]}"
TSAN_OPTIONS="halt_on_error=1 second_deadlock_stack=1 ${TSAN_OPTIONS:-}" "$out/gate_functions_test_tsan"

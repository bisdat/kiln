#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host pilot test for combat.applyDamage (damage.cpp) migrated onto kiln.gate.functions (ASan+UBSan, no Wine, no game).
# Output: $KILN_OUT/combat-tests.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../../build}/combat-tests
mkdir -p "$out"
cxx=${CXX:-$(command -v g++ || command -v clang++)}

cat > "$out/damage_pilot_host.h" <<'EOF'
#pragma once
#include <chrono>
#include <cstdint>

union LARGE_INTEGER {
    int64_t QuadPart;
};
inline int QueryPerformanceFrequency(LARGE_INTEGER* f) {
    f->QuadPart = 1000000000LL;
    return 1;
}
inline int QueryPerformanceCounter(LARGE_INTEGER* c) {
    c->QuadPart = std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count();
    return 1;
}
#define EXCEPTION_EXECUTE_HANDLER 1
#define __fastcall
#define __try try
#define __except(...) catch (...)
EOF

cat > "$out/damage_pilot_lsan.supp" <<'EOF'
# damage.cpp intentionally allocates Dispatch for process lifetime (in-flight impact threads may read it).
leak:t_set_dispatcher
EOF

echo "== game_functions_damage_pilot_test (ASan + UBSan)"
"$cxx" -std=c++20 -O1 -g -pthread -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
    -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -include "$out/damage_pilot_host.h" \
    -I"$here/../../content/tests/host" \
    -I"$here/.." \
    -I"$here/../../../core/abi" \
    -I"$here/../../../core/src" \
    -I"$here/../../../third_party" \
    "$here/game_functions_damage_pilot_test.cpp" \
    "$here/../damage.cpp" \
    "$here/../../../core/src/services/game_functions_core.cpp" \
    -o "$out/game_functions_damage_pilot_test"
LSAN_OPTIONS="suppressions=$out/damage_pilot_lsan.supp ${LSAN_OPTIONS:-}" "$out/game_functions_damage_pilot_test"

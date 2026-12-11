#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.combat.cast's core (SpellEvents' start, ready and SpawnImpact releases, since 0.2.0-dev.32.37) on the host: no game,
# no Wine; ASan+UBSan. The sigdb half is cast_sigdb_test.py (needs the exes).
#   native/services/combat/tests/cast_test.sh      Output: $KILN_OUT/combat-cast (default /tmp/kiln-combat-tests).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=/tmp/kiln-combat-tests}"
out=$KILN_OUT/combat-cast
mkdir -p "$out"
cxx=${CXX:-g++}
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$here/../../../core/abi" "$here/cast_test.cpp" -o "$out/cast-test"
"$out/cast-test"

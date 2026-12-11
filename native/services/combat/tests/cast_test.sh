#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.combat.cast's core (SpellEvents' start, ready, SpawnImpact releases and refunds, since 0.2.0-dev.32.37) and
# kiln.combat.release's (a spell's direction and launch speed, the extras) on the host: no game, no Wine; ASan+UBSan,
# then TSan (the refund waivers and each worker's shot). The sigdb halves are cast_sigdb_test.py and
# release_sigdb_test.py (they need the exes).
#   native/services/combat/tests/cast_test.sh      Output: $KILN_OUT/combat-cast (default /tmp/kiln-combat-tests).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=/tmp/kiln-combat-tests}"
out=$KILN_OUT/combat-cast
mkdir -p "$out"
cxx=${CXX:-g++}
for t in cast release; do
  "$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
      -I"$here/../../../core/abi" "$here/${t}_test.cpp" -o "$out/$t-test"
  "$out/$t-test"
  "$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread \
      -I"$here/../../../core/abi" "$here/${t}_test.cpp" -o "$out/$t-test-tsan"
  setarch "$(uname -m)" -R "$out/$t-test-tsan"
done

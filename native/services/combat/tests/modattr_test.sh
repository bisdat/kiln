#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.combat.modattr's core (mods' own attributes, since 0.2.0-dev.32.37) on the host: no game, no Wine. ASan+UBSan,
# then TSan (the natives' handler on many threads with lock-free readers; ASLR off for TSan's shadow memory). The same for
# the item bonuses (modattr_equip_test.cpp: the equipment layer, the table, the applier; the reflection over the repository's
# sigdb/types captures).
#   native/services/combat/tests/modattr_test.sh      Output: $KILN_OUT/combat-modattr (default /tmp/kiln-combat-tests).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=/tmp/kiln-combat-tests}"
out=$KILN_OUT/combat-modattr
mkdir -p "$out"
cxx=${CXX:-g++}
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/modattr_test.cpp" -o "$out/modattr-test"
"$out/modattr-test"
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread -DMODATTR_TSAN \
    "$here/modattr_test.cpp" -o "$out/modattr-test-tsan"
setarch "$(uname -m)" -R "$out/modattr-test-tsan"
sigdb=$here/../../../../sigdb
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
    -isystem "$here/../../../third_party" "$here/modattr_equip_test.cpp" -o "$out/modattr-equip-test"
"$out/modattr-equip-test" "$sigdb"
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread -DMODATTR_TSAN \
    -isystem "$here/../../../third_party" "$here/modattr_equip_test.cpp" -o "$out/modattr-equip-test-tsan"
setarch "$(uname -m)" -R "$out/modattr-equip-test-tsan" "$sigdb"

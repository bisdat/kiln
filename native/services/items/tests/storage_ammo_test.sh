#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.items.client v3 storage_cells, the pure part (storage_ammo_logic.h, GitHub #186): the ABI layout, the argument
# check, which of the game's answers are filled, and the sequence-locked table across threads
# (tests/storage_ammo_test.cpp), on the host under ASan and UBSan: no Wine, no game. KILN_TSAN=1 also builds and runs it
# under ThreadSanitizer (the table's readers race its writer on purpose; run with ASLR off where TSan needs it:
# setarch "$(uname -m)" -R). Output: $KILN_OUT/items-host-tests.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../../build}/items-host-tests
mkdir -p "$out"
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I"$here/../../../core/abi" "$here/storage_ammo_test.cpp" -o "$out/storage_ammo_test"
"$out/storage_ammo_test"
if [ "${KILN_TSAN:-0}" = 1 ]; then
    g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread \
        -I"$here/../../../core/abi" "$here/storage_ammo_test.cpp" -o "$out/storage_ammo_test_tsan"
    TSAN_OPTIONS=halt_on_error=1 "$out/storage_ammo_test_tsan"
fi

#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Invisible players' client side (self_invisible_logic.h): body visibility and attachment ownership, the attachment stage's choice per entity and the shared step tables: plain logic, no game, GPU or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/ui-host-test
mkdir -p "$out"
# Check the production bindings as well as the portable attachment logic. The original regression
# came from an extra After stage which cleared the replicated body Hide before drawing.
if grep -En '"local_player_hide"|outlineSet(Dissolve(Edge)?|Transparency)::call' "$here/../self_invisible.cpp"; then
    echo "self_invisible: leave the local player's body visibility to the game" >&2
    exit 1
fi
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "$here/self_invisible_test.cpp" -o "$out/self_invisible_test"
"$out/self_invisible_test"

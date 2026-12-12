#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Invisible players' client side (self_invisible_logic.h): a player's own Hide left to the game, whose an attached entity
# is, the attachment stage's choice per entity and the shared step tables: plain logic, no game, GPU or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/ui-host-test
mkdir -p "$out"
# The production file too: no stage on local_player_hide (the r6 regression: an After stage there cleared the local
# player's replicated Hide, and the dissolve it then set does not show on player materials) and no renderer setters.
if grep -En '"local_player_hide"|outlineSet(Dissolve(Edge)?|Transparency)::call' "$here/../self_invisible.cpp"; then
    echo "self_invisible: leave the local player's body visibility to the game" >&2
    exit 1
fi
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "$here/self_invisible_test.cpp" -o "$out/self_invisible_test"
"$out/self_invisible_test"

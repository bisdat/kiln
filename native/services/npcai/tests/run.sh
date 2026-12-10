#!/usr/bin/env bash
# Native state, hook lifecycle and concurrent readers without a game or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=/tmp/kiln-npcai-tests}"
mkdir -p "$KILN_OUT/npcai-tests"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$here/../../../core/src" -I"$here/../../../third_party" \
    -c "$here/../../../core/src/services/game_functions_core.cpp" -o "$KILN_OUT/npcai-tests/game_functions_core.o"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/stubs" -I"$here/../../../core/abi" -I"$here/../../../core/src" \
    "$here/npcai_test.cpp" "$KILN_OUT/npcai-tests/game_functions_core.o" -o "$KILN_OUT/npcai-tests/npcai-test"
"$KILN_OUT/npcai-tests/npcai-test"
# villager combat bodies (since 0.2.0-dev.31.33): civilian villagers with a combat body are no one's hostile target
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/stubs" -I"$here/../../../core/abi" -I"$here/../../../core/src" \
    "$here/shield_test.cpp" "$KILN_OUT/npcai-tests/game_functions_core.o" -o "$KILN_OUT/npcai-tests/shield-test"
"$KILN_OUT/npcai-tests/shield-test"
# sheltered players (0.2.0-dev.32.1, kiln.combat.shelter): a player kiln.combat shelters is no enemy's hostile target
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/stubs" -I"$here/../../../core/abi" -I"$here/../../../core/src" \
    "$here/shelter_test.cpp" "$KILN_OUT/npcai-tests/game_functions_core.o" -o "$KILN_OUT/npcai-tests/shelter-test"
"$KILN_OUT/npcai-tests/shelter-test"

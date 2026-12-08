#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# End-to-end host test over the real gamedata_clones.cpp, gamedata_bootstruct.cpp, gamedata_walk.cpp and gamedata_packs.cpp:
# clone copyComponents, ObjectReference<LogicEntityTypeDefinition> + sibling typeId sync, and empty/typed-variant growArrays.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:?set KILN_OUT to the build directory}"
out=$KILN_OUT/content-tests
mkdir -p "$out"
echo "== clone-components-test (host)"
g++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Wno-missing-field-initializers -D__fastcall= \
    -ffunction-sections -fdata-sections -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I"$here/host" -I"$here/.." -I"$here/../../../core/abi" -I"$here/../../../third_party" \
    "$here/clone_components_test.cpp" \
    "$here/../gamedata_bootstruct.cpp" \
    "$here/../gamedata_walk.cpp" \
    "$here/../gamedata_packs.cpp" \
    -Wl,--gc-sections -o "$out/clone-components-test"
ASAN_OPTIONS=detect_leaks=0 "$out/clone-components-test"

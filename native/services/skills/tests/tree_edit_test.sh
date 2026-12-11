#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.skills (kiln#236): edits of the game's own nodes, mod sections (entry nodes), GUID configs and the login guard's
# save repair (tree_edit_test.cpp: tree.cpp and save_repair.h over a made-up resource), on the host.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:?set KILN_OUT to the build directory}"
out=$KILN_OUT/skills-host-test
mkdir -p "$out"
echo "== tree-edit-test (host)"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$here/.." -I"$here/../../../core/abi" -I"$here/../../../third_party" "$here/tree_edit_test.cpp" "$here/../tree.cpp" \
  -o "$out/tree-edit-test"
"$out/tree-edit-test"

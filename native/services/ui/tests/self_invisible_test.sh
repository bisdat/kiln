#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Invisible players' client side (self_invisible_logic.h): the stages' thread rule, whose an entity drawn on a character
# is, the attachment stage's choice per entity and the shared step tables: plain logic, no game, GPU or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/ui-host-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "$here/self_invisible_test.cpp" -o "$out/self_invisible_test"
"$out/self_invisible_test"

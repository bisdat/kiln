#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# The CmdExecute gate for Kiln's render commands (cmd_window.h): the window, no reset, two threads. ASan/UBSan, then TSan.
# Host only, no game, GPU or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/cmd-window-test
mkdir -p "$out"
cxx=${CXX:-$(command -v g++ || command -v clang++)}
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    "$here/cmd_window_test.cpp" -o "$out/cmd_window_test"
timeout 120 "$out/cmd_window_test"
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread "$here/cmd_window_test.cpp" -o "$out/cmd_window_tsan_test"
timeout 300 "$out/cmd_window_tsan_test"

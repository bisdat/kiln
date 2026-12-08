#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../build}/native-unsupported-test
mkdir -p "$out"
"${CXX:-clang++}" -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/native_unsupported_test.cpp" -o "$out/native_unsupported_test"
"$out/native_unsupported_test"

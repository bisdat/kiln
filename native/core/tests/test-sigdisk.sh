#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host tests of sigdb's disk scan (pe_text.h, sigdb_pattern.h). With exe paths it also runs the hook simulation on
# the real game files (read only), and with --client the core's own choice of file or live code on that exe:
#   native/core/tests/test-sigdisk.sh [--server <enshrouded_server.exe>] [--client <enshrouded.exe>]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../build}/core-tests
mkdir -p "$out"
cxx=${CXX:-$(command -v clang++ || command -v g++)}
"$cxx" -std=c++20 -O2 -Wall -Wextra -I"$here/../../third_party" -o "$out/sigdisk_test" "$here/sigdisk_test.cpp"
"$out/sigdisk_test" "$@"
# sigdb checks `sig` descriptors against the function's code (services/hooks_fingerprint.cpp, decoded with Zydis)
cc=${CC:-$(command -v clang || command -v gcc)}
zy=$here/../../third_party/safetyhook
[[ $out/zydis-host.o -nt $zy/Zydis.c ]] || "$cc" -O1 -w -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD -I"$zy" -c -o "$out/zydis-host.o" "$zy/Zydis.c"
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -DZYDIS_STATIC_BUILD -DZYCORE_STATIC_BUILD \
    -I"$here/stubs" -I"$here/../abi" -I"$here/../src" -I"$here/../../third_party" -I"$zy" \
    -o "$out/sigdb_runtime_test" "$here/sigdb_runtime_test.cpp" "$here/../src/services/hooks_fingerprint.cpp" "$out/zydis-host.o"
# a kiln/sigdb as stage.sh and deploy-server.sh deploy it (server.d + its parts list, the composed client.d + its list):
# every .d file loads, none is ignored or left out (sigdb_runtime_test.cpp deployed_sigdb)
sym=$here/../../../sigdb/symbols
dep=$out/deployed-sigdb
rm -rf "$dep" && mkdir -p "$dep/server.d"
cp "$sym/server.json" "$sym/client.json" "$dep/"
cp "$sym"/server.d/*.json "$dep/server.d/"
python3 "$here/../../../tools/sigport/sides.py" parts "$dep/server.d" > /dev/null
python3 "$here/../../../tools/sigport/sides.py" compose client "$dep/client.d" > /dev/null
"$out/sigdb_runtime_test" "$out" --deployed "$dep" "$@"

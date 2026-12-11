#!/usr/bin/env bash
# kiln#244 lab: deploys a build (KILN_OUT: native DLLs in $KILN_OUT/cmake/bin, the managed host, and the mods labbot-test and
# loot-level-test in $KILN_OUT/mods) into a lab, starts it through tools/labstart, runs drive.py with a lab bot, stops it
# and keeps the logs in <out>. Run from the worktree root: mods/tests/loot-level-test/run.sh <lab> <out> [labPort]
# (KILN_LAB_ROOT selects the game build's lab root).
set -uo pipefail
lab=${1:?lab name}; out=${2:?out dir}; lport=${3:-31976}
ROOT=${KILN_LAB_ROOT:-$HOME/srv/enshrouded}
dir=${KILN_LABS:-$ROOT/labs}/$lab
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
say() { echo "[$(date +%T)] $*" | tee -a "$out/session.txt"; }
tools/deploy-server.sh "$dir" --policy any --no-build > "$out/deploy.txt" 2>&1 || { say "deploy failed: $(tail -1 "$out/deploy.txt")"; exit 1; }
for d in "$dir"/kiln/mods/*/; do
  case $(basename "$d") in labbot-test|loot-level-test) ;; *) rm -rf "${d:?}" ;; esac
done
say "mods: $(ls "$dir/kiln/mods" | tr '\n' ' ')"
mkdir -p "$dir/kiln/config" && printf '{ "labPort": %s }\n' "$lport" > "$dir/kiln/config/network.json"
rm -f "$dir/kiln/logs/kiln.log"
/mnt/Dongus/kiln-wave/tools/labstart "$lab" > "$out/start.txt" 2>&1
say "start: $(tail -1 "$out/start.txt")"
up=0
for _ in $(seq 1 450); do
  [[ -z $(tools/lab/lab.sh pid "$lab") ]] && { say "the server exited during start"; break; }
  if python3 -I tools/labbot/labbot.py --port "$lport" status > "$out/status.json" 2>/dev/null &&
     grep -q '"available": true' "$out/status.json"; then up=1; break; fi
  sleep 2
done
rc=2
if ((up)); then
  say "LabBots available"
  LAB=$dir LAB_PORT=$lport LABBOT=$PWD/tools/labbot timeout 1800 python3 -I "$here/drive.py" > "$out/drive.txt" 2>&1
  rc=$?
  say "drive rc=$rc: $(tail -1 "$out/drive.txt")"
fi
tools/lab/lab.sh stop "$lab" > "$out/stop.txt" 2>&1
say "stopped: $(tail -1 "$out/stop.txt")"
mkdir -p "$out/logs" && cp -a "$dir/kiln/logs/." "$out/logs/" 2>/dev/null
exit $rc

#!/usr/bin/env bash
# The summon lifecycle lab (0.2.0-dev.32.37: SummonBlock despawnWith, max, onMax; Kiln.Summons): run from the root of a Kiln worktree with KILN_OUT holding a build (native DLLs in
# $KILN_OUT/cmake/bin, the managed host in $KILN_OUT/host) and the mods summon-lifecycle-test and labbot-test in $KILN_OUT/mods.
#   KILN_LAB_ROOT=<root> mods/tests/summon-lifecycle-test/run.sh <lab> <out> [labPort]
# Deploys (no build), keeps only summon-lifecycle-test and labbot-test, starts the lab with tools/labstart, sends one lab bot
# (drive.py) and stops the lab when the mod says "done". The PASS/FAIL lines go to <out>/summary.txt.
set -uo pipefail
lab=${1:?lab name}; out=${2:?out dir}; lport=${3:-34562}
LABS=${KILN_LAB_ROOT:-$HOME/srv/enshrouded}/labs
dir=$LABS/$lab
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
say() { echo "[$(date +%T)] $*" | tee -a "$out/session.txt"; }
tools/deploy-server.sh "$dir" --policy any --no-build > "$out/deploy.txt" 2>&1 || { say "deploy failed: $(tail -1 "$out/deploy.txt")"; exit 1; }
for d in "$dir"/kiln/mods/*/; do
  case $(basename "$d") in summon-lifecycle-test|labbot-test) ;; *) rm -rf "${d:?}" ;; esac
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
  LAB=$dir LAB_PORT=$lport LABBOT=$PWD/tools/labbot timeout 1300 python3 -I "$here/drive.py" > "$out/drive.txt" 2>&1
  rc=$?
  say "drive rc=$rc: $(tail -1 "$out/drive.txt")"
fi
tools/lab/lab.sh stop "$lab" > "$out/stop.txt" 2>&1
say "stopped: $(tail -1 "$out/stop.txt")"
mkdir -p "$out/logs" && cp -a "$dir/kiln/logs/." "$out/logs/" 2>/dev/null
grep -E 'summon-lifecycle-test: (PASS|FAIL|done)' "$out/logs/kiln.log" | sed 's/.*summon-lifecycle-test: //' | tee "$out/summary.txt"
grep -q 'FAIL' "$out/summary.txt" && rc=1
exit $rc

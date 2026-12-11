#!/usr/bin/env bash
# The attributes lab (lane attr-core): one server session with one lab bot, driven by drive.py. Run from the worktree root
# with KILN_OUT holding a build (native DLLs in $KILN_OUT/cmake/bin, the managed host in $KILN_OUT/host) and the mods
# labbot-test and attributes-test in $KILN_OUT/mods:
#   mods/tests/attributes-test/run.sh <lab> <out> [queryPort] [labPort]
set -uo pipefail
lab=${1:?lab name}; out=${2:?out dir}; qport=${3:-31761}; lport=${4:-31995}
LABS=${KILN_LABS:-$HOME/srv/enshrouded/labs}
LABSTART=${LABSTART:-/mnt/Dongus/kiln-wave/tools/labstart}
dir=$LABS/$lab
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
say() { echo "[$(date +%T)] $*" | tee -a "$out/session.txt"; }
[[ -d $dir ]] || tools/lab/lab.sh new "$lab" "$qport" > "$out/new.txt" 2>&1
tools/deploy-server.sh "$dir" --policy any --no-build > "$out/deploy.txt" 2>&1 || { say "deploy failed: $(tail -1 "$out/deploy.txt")"; exit 1; }
for d in "$dir"/kiln/mods/*/; do
  case $(basename "$d") in labbot-test|attributes-test) ;; *) rm -rf "${d:?}" ;; esac
done
say "mods: $(ls "$dir/kiln/mods" | tr '\n' ' ')"
mkdir -p "$dir/kiln/config"  # a new lab's first deploy has no config folder yet
printf '{ "labPort": %s }\n' "$lport" > "$dir/kiln/config/network.json"
rm -f "$dir/kiln/logs/kiln.log"
"$LABSTART" "$lab" > "$out/start.txt" 2>&1
say "start: $(tail -1 "$out/start.txt")"
up=0
for _ in $(seq 1 450); do
  [[ -z $(tools/lab/lab.sh pid "$lab") ]] && { say "the server exited during start"; break; }
  if python3 -I tools/labbot/labbot.py --port "$lport" status > "$out/status.json" 2>/dev/null && grep -q '"available": true' "$out/status.json"; then up=1; break; fi
  sleep 2
done
rc=2
if ((up)); then
  say "LabBots available"
  LAB=$dir LAB_PORT=$lport LABBOT=$PWD/tools/labbot timeout 600 python3 -I "$here/drive.py" > "$out/drive.txt" 2>&1
  rc=$?
  say "drive rc=$rc: $(tail -1 "$out/drive.txt")"
fi
tools/lab/lab.sh stop "$lab" > "$out/stop.txt" 2>&1
say "stopped: $(tail -1 "$out/stop.txt")"
mkdir -p "$out/logs" && cp -a "$dir/kiln/logs/." "$out/logs/" 2>/dev/null
grep -h "attributes-test: \(PASS\|FAIL\)" "$out/logs/kiln.log" > "$out/summary.txt" 2>/dev/null
grep -hE 'PASS|FAIL|DONE' "$out/drive.txt" | tail -3
exit $rc

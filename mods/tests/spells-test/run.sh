#!/usr/bin/env bash
# The spells lab (0.2.0-dev.32.37): run from the root of a Kiln worktree with KILN_OUT holding a build (native DLLs in
# $KILN_OUT/cmake/bin, the managed host in $KILN_OUT/host) and the spells-test mod in $KILN_OUT/mods.
#   KILN_LAB_ROOT=<root> mods/tests/spells-test/run.sh <lab> <out> [labPort]
# Deploys (no build), keeps only spells-test, installs this tree's reflection-checked candidate record in the lab alone (as
# kilnctl's gate does in its copy) so the rows no lab has proven on this build yet (the spell links) take edits there,
# starts the lab with tools/labstart and stops it when the mod says "done" (it joins its own lab bot). The PASS/FAIL lines go
# to <out>/summary.txt.
set -uo pipefail
lab=${1:?lab name}; out=${2:?out dir}; lport=${3:-34595}
LABS=${KILN_LAB_ROOT:-$HOME/srv/enshrouded}/labs
dir=$LABS/$lab
mkdir -p "$out"
say() { echo "[$(date +%T)] $*" | tee -a "$out/session.txt"; }
tools/deploy-server.sh "$dir" --policy any --no-build > "$out/deploy.txt" 2>&1 || { say "deploy failed: $(tail -1 "$out/deploy.txt")"; exit 1; }
for d in "$dir"/kiln/mods/*/; do
  case $(basename "$d") in spells-test) ;; *) rm -rf "${d:?}" ;; esac
done
say "mods: $(ls "$dir/kiln/mods" | tr '\n' ' ')"
# LabBots (the mod joins its own bot) answers only on a lab server: kiln.net's lab port
mkdir -p "$dir/kiln/config" && printf '{ "labPort": %s }\n' "$lport" > "$dir/kiln/config/network.json"
C=$out/candidate; rm -rf "$C"; mkdir -p "$C/regmap"; cp -a "$dir/kiln/regmap/common" "$C/regmap/"; cp -a schema "$C/"
python3 -I -B tools/registrygen/regmap_check.py --root "$C" --exe "$dir/enshrouded_server.exe" --record --side server > "$C/regmap_check.log" 2>&1
sha=$(sha256sum "$dir/enshrouded_server.exe" | cut -d' ' -f1)
python3 -I - "$C/regmap/server/$sha.json" "$dir/kiln/regmap/server/$sha.json" "$dir/kiln/regmap/common" <<'PY' || { say "no candidate record: $(tail -3 "$C/regmap_check.log")"; exit 1; }
import hashlib, json, pathlib, sys
rec = json.loads(pathlib.Path(sys.argv[1]).read_text())
assert rec["verified"] is True and rec["side"] == "server"
common = sorted(pathlib.Path(sys.argv[3]).glob("*.json"))
rec["regmapDigest"] = hashlib.sha256("".join(f"{f.name}\n{hashlib.sha256(f.read_bytes()).hexdigest()}\n" for f in common).encode()).hexdigest()
pathlib.Path(sys.argv[2]).write_text(json.dumps(rec, indent=2) + "\n")
print("candidate:", {q: rec["rows"].get(q) for q in ("items.placedTemplate", "items.ability", "items.debuff", "items.debuffDuration")})
PY
say "server exe $sha; candidate installed"
rm -f "$dir/kiln/logs/kiln.log"
# the casts play a spell's cast sequence with the spell as the used item (PlayerStates.Diagnostics.LabUseItem): labs only
export KILN_PLAYERSTATE_LAB=1
/mnt/Dongus/kiln-wave/tools/labstart "$lab" > "$out/start.txt" 2>&1
say "start: $(tail -1 "$out/start.txt")"
log=$dir/kiln/logs/kiln.log
for _ in $(seq 1 600); do
  [[ -z $(tools/lab/lab.sh pid "$lab") ]] && { say "the server exited"; break; }
  grep -q "spells-test: done" "$log" 2>/dev/null && break
  sleep 2
done
tools/lab/lab.sh stop "$lab" > "$out/stop.txt" 2>&1
say "stopped: $(tail -1 "$out/stop.txt")"
mkdir -p "$out/logs" && cp -a "$dir/kiln/logs/." "$out/logs/" 2>/dev/null
grep -aE 'spells-test: (PASS|FAIL|INFO|done)' "$out/logs/kiln.log" | sed 's/.*spells-test: //' | tee "$out/summary.txt"
grep -aE 'registry|refused' "$out/logs/kiln.log" | grep -a -i 'spells-test' | cut -c1-400 > "$out/registry-lines.txt"
rc=0; grep -q '^FAIL' "$out/summary.txt" && rc=1; grep -q '^done' "$out/summary.txt" || rc=2
exit $rc

#!/usr/bin/env bash
# The registry add names lab (0.2.0-dev.32.37, lane G): run from the root of a Kiln worktree with KILN_OUT holding a build (native
# DLLs in $KILN_OUT/cmake/bin, the managed host in $KILN_OUT/host) and the registry-add-names-test mod in $KILN_OUT/mods.
#   KILN_LAB_ROOT=<root> mods/tests/registry-add-names-test/run.sh <lab> <out>
# Deploys (no build), keeps only registry-add-names-test, starts the lab with tools/labstart, stops it when the mod says DONE, and
# reads registry.json's added rows (texts, textsBy). The PASS/FAIL lines go to <out>/summary.txt. A dedicated server shows no
# text: what a client shows is not proven here (the bot cannot see a tooltip); the server reads back what its definitions carry.
set -uo pipefail
lab=${1:?lab name}; out=${2:?out dir}
LABS=${KILN_LAB_ROOT:-$HOME/srv/enshrouded}/labs
dir=$LABS/$lab
M=registry-add-names-test
mkdir -p "$out"
say() { echo "[$(date +%T)] $*" | tee -a "$out/session.txt"; }
tools/deploy-server.sh "$dir" --policy any --no-build > "$out/deploy.txt" 2>&1 || say "deploy said: $(tail -1 "$out/deploy.txt")"
for d in "$dir"/kiln/mods/*/; do
  case $(basename "$d") in "$M") ;; *) rm -rf "${d:?}" ;; esac
done
say "mods: $(ls "$dir/kiln/mods" | tr '\n' ' ')"
rm -f "$dir/kiln/logs/kiln.log" "$dir/kiln/state/registry.json"
/mnt/Dongus/kiln-wave/tools/labstart "$lab" > "$out/start.txt" 2>&1
say "start: $(tail -1 "$out/start.txt")"
log=$dir/kiln/logs/kiln.log
for _ in $(seq 1 600); do
  [[ -z $(tools/lab/lab.sh pid "$lab") ]] && { say "the server exited"; break; }
  grep -q "$M: DONE" "$log" 2>/dev/null && break
  sleep 2
done
sleep 3
cp -a "$dir/kiln/state/registry.json" "$out/registry.json" 2>/dev/null
tools/lab/lab.sh stop "$lab" > "$out/stop.txt" 2>&1
say "stopped: $(tail -1 "$out/stop.txt")"
mkdir -p "$out/logs" && cp -a "$dir/kiln/logs/." "$out/logs/" 2>/dev/null
grep -aE "$M: (PASS|FAIL|DONE|tags|the like|the perk)" "$out/logs/kiln.log" | sed "s/.*$M: //" | tee "$out/summary.txt"
python3 -I - "$out/registry.json" <<'PY' | tee -a "$out/summary.txt"
import json, sys
try:
    doc = json.load(open(sys.argv[1]))
except Exception as e:
    print(f"FAIL registry.json not read: {e}"); sys.exit(0)
rows = {r["id"]: r for r in doc.get("added", []) if r.get("id", "").startswith("registry-add-names-test:")}
lance, plain, pack = rows.get("registry-add-names-test:lance"), rows.get("registry-add-names-test:plain_logs"), rows.get("registry-add-names-test:pack_lance")
ok = lance and lance.get("texts", {}).get("name") == {"*": "Frost Lance", "de": "Frostlanze", "fr": "Lance de givre"} and lance.get("textsBy", {}).get("name") == ["registry-add-names-test", "registry-add-names-test"]
print(("PASS" if ok else "FAIL") + f" registry.json's added row of the lance has its texts and writers: {json.dumps(lance and {k: lance.get(k) for k in ('texts', 'textsBy', 'displayName')})}")
ok = plain is not None and "texts" not in plain
print(("PASS" if ok else "FAIL") + f" the plain item's row has no texts (its like item's): {json.dumps(plain and {k: plain.get(k) for k in ('displayName', 'displayNameSource')})}")
# review: the report names an added entry as its DisplayName does, from the start: its own name, else its like item's
wood = next((r for k in ("fields", "added", "conflicts") for r in doc.get(k, []) if r.get("id") == "game:material_t1_wood_logs" and "displayName" in r), None)
ok = lance and lance.get("displayName") == "Frost Lance" and lance.get("displayNameSource") == "mod"
print(("PASS" if ok else "FAIL") + f" registry.json names the lance by its own name: {json.dumps(lance and {k: lance.get(k) for k in ('displayName', 'displayNameSource')})}")
ok = plain and plain.get("displayName") not in (None, "Plain Logs") and plain.get("displayNameSource") != "derived"
print(("PASS" if ok else "FAIL") + f" and the plain item by its like item's name, not one made from its id: {json.dumps(plain and {k: plain.get(k) for k in ('displayName', 'displayNameSource')})}")
german = rows.get("registry-add-names-test:german_logs")
ok = german and german.get("displayName") == "Deutsche Scheite" and german.get("texts", {}).get("name") == {"de": "Deutsche Scheite"}
print(("PASS" if ok else "FAIL") + f" the German-only item's row: {json.dumps(german and {k: german.get(k) for k in ('texts', 'displayName')})}")
ok = pack and pack.get("texts", {}).get("name", {}).get("de") == "Packlanze"
print(("PASS" if ok else "FAIL") + f" the data pack's item row: {json.dumps(pack and pack.get('texts'))}")
refused = [r for r in doc.get("refused", []) if r.get("mod") == "registry-add-names-test"]
print(("PASS" if not refused else "FAIL") + f" no refusals of the mod: {json.dumps(refused)[:600]}")
PY
rc=0; grep -q '^FAIL' "$out/summary.txt" && rc=1; grep -q '^DONE' "$out/summary.txt" || rc=2
exit $rc

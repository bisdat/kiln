#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Publishes build packs (docs/kiln/build-packs.md) to frostdev.io: the release session runs it by hand, after
# tools/packs/buildpack.py build / index add / index withdraw. This is the step that reaches players. It asks before each
# remote change (--yes skips the questions; --dry-run prints every remote command instead of running it).
#   tools/packs/publish.sh PACKS_DIR --host SSH_HOST [--yes] [--dry-run]
# PACKS_DIR holds index.json and the <id>.zip of every pack it lists (a withdrawn pack's zip may be missing).
# --host: the frostdev.io web server as ssh knows it (or KILN_RELEASE_HOST); the files go to
#   $KILN_RELEASE_DIR/downloads/packs/ there, default /opt/frostdev-downloads/kiln (the folder nginx serves as
#   /kiln/downloads/, as tools/release/publish.sh uses it), so the index is https://frostdev.io/kiln/downloads/packs/index.json
#   and a pack https://frostdev.io/kiln/downloads/packs/<id>.zip. No nginx change: /kiln/downloads/ is served already.
# 1. Checks the folder: buildpack.py index check --packs (every listed, not withdrawn pack validates against its entry).
# 2. Uploads the pack zips that are not on the host yet (a pack id is never reused, so an existing file is never
#    replaced; rsync --ignore-existing), and nothing is ever deleted there (a withdrawn pack stays listed as withdrawn).
# 3. Reads every zip back over https as the launcher does (no redirect followed) and stops before the index when one is
#    not the local file (a reused id that --ignore-existing kept, a cache, a redirect).
# 4. Uploads index.json through a temporary name and a rename, so the index never names a pack that is not there yet, and
#    reads it back the same way.
# Integrity is TLS plus the sha256 in the index (owner 12-01): there is no signature. A withdrawal is
# `buildpack.py index withdraw` and this script again: launchers and kilnctl remove the pack at their next index fetch.
# The old-release move to R2 (frostdev.io/ops/kiln-move-old-to-r2.sh) touches release version folders only, never
# downloads/packs/.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
dir="" host=${KILN_RELEASE_HOST:-} remote=${KILN_RELEASE_DIR:-/opt/frostdev-downloads/kiln} yes=0 dry=0
url=${KILN_PACKS_URL:-https://frostdev.io/kiln/downloads/packs}
while (($#)); do
  case $1 in
    --host) host=$2; shift 2 ;;
    --yes) yes=1; shift ;;
    --dry-run) dry=1; yes=1; shift ;;
    -*) echo "unknown option $1" >&2; exit 2 ;;
    *) dir=$(realpath "$1"); shift ;;
  esac
done
[[ -d $dir && -f $dir/index.json && -n $host ]] || { echo "usage: $0 PACKS_DIR --host SSH_HOST [--yes] [--dry-run] (PACKS_DIR holds index.json)" >&2; exit 2; }
ask() { ((yes)) && return 0; read -r -p "$1 [y/N] " a; [[ $a == y || $a == Y ]]; }
r() { if ((dry)); then printf 'would run:'; printf ' %q' "$@"; echo; else "$@"; fi; }

python3 -I "$here/buildpack.py" index check "$dir/index.json" --packs "$dir" || { echo "the index or a pack does not check; nothing published" >&2; exit 1; }
# the zips the index names and that are here (a withdrawn pack's may be gone)
mapfile -t zips < <(python3 -I - "$dir/index.json" "$dir" <<'PY'
import json, os, sys
doc = json.load(open(sys.argv[1]))
for e in doc["packs"]:
    if os.path.isfile(os.path.join(sys.argv[2], e["file"])):
        print(e["file"])
PY
)
withdrawn=$(python3 -I -c 'import json,sys; print(sum(1 for e in json.load(open(sys.argv[1]))["packs"] if e["withdrawn"]))' "$dir/index.json")
echo "index: ${#zips[@]} pack file(s) here, $withdrawn withdrawn; target $host:$remote/downloads/packs/ ($url/)"
ask "upload the packs and the index to $host?" || { echo "nothing published"; exit 1; }
r ssh "$host" mkdir -p "$remote/downloads/packs"
if ((${#zips[@]})); then
  (cd "$dir" && r rsync -a --ignore-existing --chmod=F644 "${zips[@]}" "$host:$remote/downloads/packs/")
fi
# what a launcher reads at a URL: https, no redirect followed (-L left out on purpose), a failure for any status but 2xx
readback() { curl -fsS --proto '=https' --connect-timeout 15 --max-time "$2" "$1" | sha256sum | cut -d' ' -f1; }
if ((dry)); then
  for z in "${zips[@]}"; do echo "would check: $url/$z reads back as $dir/$z"; done
else
  for z in "${zips[@]}"; do
    w=$(sha256sum "$dir/$z" | cut -d' ' -f1)
    g=$(readback "$url/$z" 120 || true)
    [[ $g == "$w" ]] || { echo "$url/$z does not read back as the local file: the index was not published" >&2; exit 1; }
    echo "  $z ok"
  done
fi
r rsync -a --chmod=F644 "$dir/index.json" "$host:$remote/downloads/packs/.index.json.new"
r ssh "$host" mv -f "$remote/downloads/packs/.index.json.new" "$remote/downloads/packs/index.json"
want=$(sha256sum "$dir/index.json" | cut -d' ' -f1)
update_packs_status_feed() {
  local feed_cli
  feed_cli=$(cd "$here/../.." && pwd)/tools/status/feed.py
  [[ -f $feed_cli ]] || return 0
  local packs_updated packs_build tmp_feed q_status_dir q_feed_path q_new_path
  packs_updated=$(python3 -I -c 'import json,sys,datetime; d=json.load(open(sys.argv[1])); print(d.get("updated") or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"))' "$dir/index.json" 2>/dev/null || true)
  packs_build=$(python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); builds=[str(b["steam_build"]) for p in reversed(d.get("packs",[])) if not p.get("withdrawn") for b in p.get("builds",[]) if b.get("steam_build")]; print(builds[0] if builds else "")' "$dir/index.json" 2>/dev/null || true)
  tmp_feed=$(mktemp) || { echo "WARNING: status feed ($host:$remote/status/feed.json) temp file failed; continuing (non-fatal)." >&2; return 0; }
  printf -v q_status_dir '%q' "$remote/status"
  printf -v q_feed_path '%q' "$remote/status/feed.json"
  printf -v q_new_path '%q' "$remote/status/.feed.json.new"
  if ((dry)); then
    echo "would fetch $host:$remote/status/feed.json into $tmp_feed (or initialize empty feed if absent)"
    echo "would run: python3 -I $feed_cli set-packs $tmp_feed --updated-at=${packs_updated:-<now>} --index-sha256=$want${packs_build:+ --latest-build=$packs_build}"
    r ssh "$host" "mkdir -p $q_status_dir"
    r rsync -a --chmod=F644 "$tmp_feed" "$host:$remote/status/.feed.json.new"
    r ssh "$host" "chmod 0644 $q_new_path && mv -f $q_new_path $q_feed_path"
    rm -f "$tmp_feed"
    return 0
  fi
  local fetch_rc=0 ok=1
  ssh "$host" "if test -f $q_feed_path; then cat $q_feed_path; else exit 44; fi" >"$tmp_feed" 2>/dev/null || fetch_rc=$?
  if ((fetch_rc == 44)); then
    : >"$tmp_feed"
  elif ((fetch_rc != 0)); then
    ok=0
  fi
  local args=(set-packs "$tmp_feed" "--updated-at=$packs_updated" "--index-sha256=$want")
  [[ -n $packs_build ]] && args+=("--latest-build=$packs_build")
  if ((ok)) \
    && python3 -I "$feed_cli" "${args[@]}" \
    && chmod 0644 "$tmp_feed" \
    && ssh "$host" "mkdir -p $q_status_dir" \
    && rsync -a --chmod=F644 "$tmp_feed" "$host:$remote/status/.feed.json.new" \
    && ssh "$host" "chmod 0644 $q_new_path && mv -f $q_new_path $q_feed_path"; then
    echo "https://frostdev.io/kiln/status/feed.json updated for packs ($want)"
  else
    echo "WARNING: status feed ($host:$remote/status/feed.json) packs metadata was not updated; continuing (non-fatal)." >&2
  fi
  rm -f "$tmp_feed"
}
if ((dry)); then
  update_packs_status_feed
  echo "dry run: nothing was sent"
  exit 0
fi
got=$(readback "$url/index.json" 60 || true)
[[ $got == "$want" ]] || { echo "WARNING: $url/index.json does not read back as the local index (a cache, or the upload failed)" >&2; exit 1; }
echo "$url/index.json is live ($want)"
update_packs_status_feed

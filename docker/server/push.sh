#!/usr/bin/env bash
set -euo pipefail

release_dir=""
channel="dev"
version=""
registry="registry.frostdev.io/kiln/server"
ghcr_repo="ghcr.io/frostdev-ops/kiln-server"
with_ghcr=0
add_latest=1
yes=0
dry_run=0
extra_tags=()

usage() {
  cat >&2 <<EOF
usage: $0 [options]
  --release-dir DIR     Detect version from kiln-runtime-*.zip or kiln-server-*.zip in DIR
  --version VER         Image version tag to push (optional if --tag or --release-dir given)
  --channel dev|beta    Channel tag (default: dev)
  --registry IMAGE      Primary image repository (default: $registry)
  --ghcr                Also push $ghcr_repo mirror tags
  --tag TAG             Extra tag to push (repeatable)
  --no-latest           Do not push :latest tag
  --yes                 Skip confirmation prompt
  --dry-run             Print docker push commands without executing
EOF
  exit 2
}

while (($#)); do
  case $1 in
    --release-dir) release_dir=$(realpath "$2"); shift 2 ;;
    --version) version=$2; shift 2 ;;
    --channel) channel=$2; shift 2 ;;
    --registry) registry=$2; shift 2 ;;
    --ghcr) with_ghcr=1; shift ;;
    --tag) extra_tags+=("$2"); shift 2 ;;
    --no-latest) add_latest=0; shift ;;
    --yes) yes=1; shift ;;
    --dry-run) dry_run=1; yes=1; shift ;;
    -h|--help) usage ;;
    *) echo "unknown option: $1" >&2; usage ;;
  esac
done

case $channel in
  dev|beta) ;;
  *) echo "--channel must be dev or beta, got: $channel" >&2; exit 2 ;;
esac

if [[ -z $version && -n $release_dir ]]; then
  [[ -d $release_dir ]] || { echo "release dir not found: $release_dir" >&2; exit 1; }
  shopt -s nullglob
  for cand in \
    "$release_dir"/runtime/kiln-runtime-*.zip \
    "$release_dir"/kiln-runtime-*.zip \
    "$release_dir"/runtime/kiln-server-*.zip \
    "$release_dir"/kiln-server-*.zip; do
    version=$(basename "$cand" .zip)
    version=${version#kiln-runtime-}
    version=${version#kiln-server-}
    break
  done
  shopt -u nullglob
  if [[ $channel == "beta" && -f $release_dir/updates/github/latest.json ]]; then
    beta_num=$(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d.get("kiln",{}).get("beta") or "")' "$release_dir/updates/github/latest.json" 2>/dev/null || true)
    if [[ -n $beta_num && -n $version && $version != *-beta.* ]]; then
      version="${version}-beta.${beta_num}"
    fi
  fi
fi

tags=("$channel")
if [[ -n $version && $version != "latest" ]]; then
  tags+=("$version")
fi
if (( add_latest )) && [[ $channel == "dev" ]]; then
  tags+=("latest")
fi
for t in "${extra_tags[@]}"; do
  tags+=("$t")
done

refs=()
declare -A seen_ref=()
add_ref() {
  local ref=$1
  if [[ -z ${seen_ref[$ref]+x} ]]; then
    seen_ref[$ref]=1
    refs+=("$ref")
  fi
}

for t in "${tags[@]}"; do
  add_ref "${registry}:${t}"
  if (( with_ghcr )); then
    add_ref "${ghcr_repo}:${t}"
  fi
done

echo "Docker image tags to push:"
for ref in "${refs[@]}"; do
  echo "  $ref"
done

if (( ! yes )); then
  read -r -p "Push these Docker image tags? [y/N] " ans
  [[ $ans == [yY] || $ans == [yY][eE][sS] ]] || { echo "aborted" >&2; exit 1; }
fi

for ref in "${refs[@]}"; do
  if (( dry_run )); then
    echo "+ docker push $ref"
  else
    docker push "$ref"
  fi
done

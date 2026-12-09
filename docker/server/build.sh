#!/usr/bin/env bash
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
repo_dir=$(cd "$here/../.." && pwd)

release_dir=""
from_source=0
bundle_override=""
channel="dev"
version=""
registry="registry.frostdev.io/kiln/server"
ghcr_repo="ghcr.io/frostdev-ops/kiln-server"
with_ghcr=0
add_latest=1
no_cache=0
dry_run=0
platform=""
extra_tags=()

usage() {
  cat >&2 <<EOF
usage: $0 [options]
  --release-dir DIR     Stage kilnctl + kiln-runtime-*.zip from a Kiln release directory
  --from-source         Build kilnctl from workspace source with Cargo before Docker build
  --bundle PATH         Explicit kiln-runtime-*.zip or kiln-server-*.zip when using --from-source
  --channel dev|beta    Kiln release channel (default: dev)
  --version VER         Kiln version to fetch/tag (default: release dir version or latest)
  --registry IMAGE      Primary image repository (default: $registry)
  --ghcr                Also tag $ghcr_repo
  --tag TAG             Add explicit extra image tag (repeatable)
  --no-latest           Do not add :latest tag even on dev channel
  --platform PLAT       Pass --platform to docker build (e.g. linux/amd64)
  --no-cache            Pass --no-cache to docker build
  --dry-run             Resolve tags and print docker build command without executing
EOF
  exit 2
}

while (($#)); do
  case $1 in
    --release-dir) release_dir=$(realpath "$2"); shift 2 ;;
    --from-source) from_source=1; shift ;;
    --bundle) bundle_override=$(realpath "$2"); shift 2 ;;
    --channel) channel=$2; shift 2 ;;
    --version) version=$2; shift 2 ;;
    --registry) registry=$2; shift 2 ;;
    --ghcr) with_ghcr=1; shift ;;
    --tag) extra_tags+=("$2"); shift 2 ;;
    --no-latest) add_latest=0; shift ;;
    --platform) platform=$2; shift 2 ;;
    --no-cache) no_cache=1; shift ;;
    --dry-run) dry_run=1; shift ;;
    -h|--help) usage ;;
    *) echo "unknown option: $1" >&2; usage ;;
  esac
done

case $channel in
  dev|beta) ;;
  *) echo "--channel must be dev or beta, got: $channel" >&2; exit 2 ;;
esac

artifacts_dir="$here/.artifacts"
cleanup() {
  find "$artifacts_dir" -mindepth 1 ! -name '.keep' -delete 2>/dev/null || true
}
trap cleanup EXIT

cleanup
mkdir -p "$artifacts_dir"

staged_version=""

if [[ -n $release_dir ]]; then
  [[ -d $release_dir ]] || { echo "release dir not found: $release_dir" >&2; exit 1; }
  kctl_src=""
  for cand in "$release_dir/runtime/kilnctl" "$release_dir/kilnctl"; do
    if [[ -f $cand ]]; then
      kctl_src=$cand
      break
    fi
  done
  [[ -n $kctl_src ]] || { echo "kilnctl not found under $release_dir" >&2; exit 1; }

  bundle_src=""
  shopt -s nullglob
  for cand in \
    "$release_dir"/runtime/kiln-runtime-*.zip \
    "$release_dir"/kiln-runtime-*.zip \
    "$release_dir"/runtime/kiln-server-*.zip \
    "$release_dir"/kiln-server-*.zip; do
    bundle_src=$cand
    break
  done
  shopt -u nullglob
  [[ -n $bundle_src ]] || { echo "kiln-runtime-*.zip or kiln-server-*.zip not found under $release_dir" >&2; exit 1; }

  staged_version=$(basename "$bundle_src" .zip)
  staged_version=${staged_version#kiln-runtime-}
  staged_version=${staged_version#kiln-server-}

  if [[ $channel == "beta" && -f $release_dir/updates/github/latest.json ]]; then
    beta_num=$(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d.get("kiln",{}).get("beta") or "")' "$release_dir/updates/github/latest.json" 2>/dev/null || true)
    if [[ -n $beta_num && $staged_version != *-beta.* ]]; then
      staged_version="${staged_version}-beta.${beta_num}"
    fi
  fi

  if (( ! dry_run )); then
    cp -f "$kctl_src" "$artifacts_dir/kilnctl"
    cp -f "$bundle_src" "$artifacts_dir/$(basename "$bundle_src")"
    if [[ -f $release_dir/SHA256SUMS ]]; then
      cp -f "$release_dir/SHA256SUMS" "$artifacts_dir/SHA256SUMS"
    fi
  fi
fi

if (( from_source )); then
  target_dir="${CARGO_TARGET_DIR:-$repo_dir/target}"
  cargo_cmd=(cargo build --release --manifest-path "$repo_dir/Cargo.toml" -p kilnctl)
  if (( dry_run )); then
    printf '+ CARGO_TARGET_DIR=%q %q' "$target_dir" "${cargo_cmd[0]}"
    printf ' %q' "${cargo_cmd[@]:1}"
    printf '\n'
  else
    CARGO_TARGET_DIR="$target_dir" "${cargo_cmd[@]}"
    cp -f "$target_dir/release/kilnctl" "$artifacts_dir/kilnctl"
  fi
fi

if [[ -n $bundle_override ]]; then
  [[ -f $bundle_override ]] || { echo "bundle not found: $bundle_override" >&2; exit 1; }
  staged_version=$(basename "$bundle_override" .zip)
  staged_version=${staged_version#kiln-runtime-}
  staged_version=${staged_version#kiln-server-}
  if (( ! dry_run )); then
    cp -f "$bundle_override" "$artifacts_dir/$(basename "$bundle_override")"
  fi
fi

if [[ -z $version ]]; then
  if [[ -n $staged_version ]]; then
    version=$staged_version
  elif (( from_source )) && [[ -x $repo_dir/tools/release/version.sh ]]; then
    ver_cmd=dev
    version=$("$repo_dir/tools/release/version.sh" "$ver_cmd" 2>/dev/null || echo "latest")
  else
    version="latest"
  fi
fi

tags=("$channel")
if [[ $version != "latest" && -n $version ]]; then
  tags+=("$version")
fi
if (( add_latest )) && [[ $channel == "dev" ]]; then
  tags+=("latest")
fi
for t in "${extra_tags[@]}"; do
  tags+=("$t")
done

# Deduplicate preserving order
dedup_tags=()
declare -A seen_tag=()
for t in "${tags[@]}"; do
  if [[ -z ${seen_tag[$t]+x} ]]; then
    seen_tag[$t]=1
    dedup_tags+=("$t")
  fi
done

docker_cmd=(
  docker build
  --build-arg "KILN_CHANNEL=$channel"
  --build-arg "KILN_VERSION=$version"
)
if [[ -n $platform ]]; then
  docker_cmd+=(--platform "$platform")
fi
if (( no_cache )); then
  docker_cmd+=(--no-cache)
fi
for t in "${dedup_tags[@]}"; do
  docker_cmd+=(-t "${registry}:${t}")
  if (( with_ghcr )); then
    docker_cmd+=(-t "${ghcr_repo}:${t}")
  fi
done
docker_cmd+=("$here")

if (( dry_run )); then
  printf '+'
  printf ' %q' "${docker_cmd[@]}"
  printf '\n'
  exit 0
fi

"${docker_cmd[@]}"

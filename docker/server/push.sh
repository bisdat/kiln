#!/usr/bin/env bash
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)

release_dir=""
channel="dev"
version=""
registry="registry.frostdev.io/kiln/server"
registry_explicit=0
registry_url=""
ghcr_repo="ghcr.io/frostdev-ops/kiln-server"
with_ghcr=0
add_latest=1
chunked=0
chunk_size=""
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
  --ghcr                Also push $ghcr_repo mirror tags via docker push
  --chunked             Force chunked oci_push.py upload even for non-frostdev registries
  --chunk-size SIZE     Chunk size for oci_push.py (default: 16MiB)
  --tag TAG             Extra tag to push (repeatable)
  --no-latest           Do not push :latest tag
  --yes                 Skip confirmation prompt
  --dry-run             Print push commands without executing
EOF
  exit 2
}

while (($#)); do
  case $1 in
    --release-dir) release_dir=$(realpath "$2"); shift 2 ;;
    --version) version=$2; shift 2 ;;
    --channel) channel=$2; shift 2 ;;
    --registry) registry=$2; registry_explicit=1; shift 2 ;;
    --ghcr) with_ghcr=1; shift ;;
    --chunked) chunked=1; shift ;;
    --chunk-size) chunk_size=$2; shift 2 ;;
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

load_registry_env() {
  local env_file=${KILN_REGISTRY_ENV:-${HOME:-}/.config/kiln-release/registry.env}
  [[ -f $env_file ]] || return 0
  # Parse allowlisted KEY=VALUE lines safely without executing shell syntax or printing secrets.
  local line key val
  while IFS= read -r line || [[ -n $line ]]; do
    line=${line%$'\r'}
    line=${line#"${line%%[![:space:]]*}"}
    [[ -z $line || $line == \#* ]] && continue
    if [[ $line == export[[:space:]]* ]]; then
      line=${line#export}
      line=${line#"${line%%[![:space:]]*}"}
    fi
    [[ $line == *=* ]] || continue
    key=${line%%=*}
    val=${line#*=}
    key=${key%"${key##*[![:space:]]}"}
    case $key in
      REGISTRY_HOST|REGISTRY_REPO|REGISTRY_PUSH_USER|REGISTRY_PUSH_TOKEN) ;;
      *) continue ;;
    esac
    val=${val#"${val%%[![:space:]]*}"}
    val=${val%"${val##*[![:space:]]}"}
    if [[ $val == \"*\" && ${#val} -ge 2 ]]; then
      val=${val:1:${#val}-2}
    elif [[ $val == \'*\' && ${#val} -ge 2 ]]; then
      val=${val:1:${#val}-2}
    fi
    if [[ -z ${!key+x} ]]; then
      printf -v "$key" '%s' "$val"
      export "${key?}"
    fi
  done < "$env_file"
  return 0
}

load_registry_env

if (( ! registry_explicit )) && [[ -n ${REGISTRY_HOST:-} && -n ${REGISTRY_REPO:-} ]]; then
  if [[ $REGISTRY_HOST == http://* || $REGISTRY_HOST == https://* ]]; then
    registry_url=${REGISTRY_HOST%/}
  fi
  host_clean=${REGISTRY_HOST#https://}
  host_clean=${host_clean#http://}
  host_clean=${host_clean%/}
  repo_clean=${REGISTRY_REPO#https://}
  repo_clean=${repo_clean#http://}
  repo_clean=${repo_clean#/}
  repo_clean=${repo_clean%/}
  if [[ -n $host_clean && $repo_clean == "${host_clean}/"* ]]; then
    repo_clean=${repo_clean#"${host_clean}/"}
  fi
  if [[ -n $host_clean && -n $repo_clean ]]; then
    registry="${host_clean}/${repo_clean}"
  fi
fi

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

primary_refs=()
ghcr_refs=()
declare -A seen_primary=()
declare -A seen_ghcr=()

for t in "${tags[@]}"; do
  pref="${registry}:${t}"
  if [[ -z ${seen_primary[$pref]+x} ]]; then
    seen_primary[$pref]=1
    primary_refs+=("$pref")
  fi
  if (( with_ghcr )); then
    gref="${ghcr_repo}:${t}"
    if [[ -z ${seen_ghcr[$gref]+x} ]]; then
      seen_ghcr[$gref]=1
      ghcr_refs+=("$gref")
    fi
  fi
done

echo "Docker image tags to push:"
for ref in "${primary_refs[@]}" "${ghcr_refs[@]}"; do
  echo "  $ref"
done

if (( ! yes )); then
  read -r -p "Push these Docker image tags? [y/N] " ans
  [[ $ans == [yY] || $ans == [yY][eE][sS] ]] || { echo "aborted" >&2; exit 1; }
fi

use_chunked=$chunked
if [[ $registry == registry.frostdev.io/* ]]; then
  use_chunked=1
fi

if (( use_chunked )); then
  if (( ! dry_run )) && [[ $registry == registry.frostdev.io/* ]] && [[ -z ${REGISTRY_PUSH_TOKEN:-} ]]; then
    echo "error: REGISTRY_PUSH_TOKEN is unset (set it in environment or ${KILN_REGISTRY_ENV:-${HOME:-}/.config/kiln-release/registry.env})" >&2
    exit 1
  fi

  source_ref="${primary_refs[0]}"
  if (( ! dry_run )); then
    for cand in "${primary_refs[@]}"; do
      if docker image inspect "$cand" >/dev/null 2>&1; then
        source_ref=$cand
        break
      fi
    done
  fi

  oci_cmd=(python3 "$here/scripts/oci_push.py" --source "$source_ref")
  if [[ -n $registry_url ]]; then
    oci_cmd+=(--registry "$registry_url")
  fi
  if [[ -n $chunk_size ]]; then
    oci_cmd+=(--chunk-size "$chunk_size")
  fi
  if [[ -n ${REGISTRY_PUSH_USER:-} ]]; then
    oci_cmd+=(--user "$REGISTRY_PUSH_USER")
  fi
  if [[ -n ${REGISTRY_PUSH_TOKEN:-} ]] || (( dry_run )); then
    oci_cmd+=(--password-env REGISTRY_PUSH_TOKEN)
  fi
  oci_cmd+=("${primary_refs[@]}")

  if (( dry_run )); then
    printf '+'
    printf ' %q' "${oci_cmd[@]}"
    printf '\n'
  else
    "${oci_cmd[@]}"
  fi
else
  for ref in "${primary_refs[@]}"; do
    if (( dry_run )); then
      echo "+ docker push $ref"
    else
      docker push "$ref"
    fi
  done
fi

for ref in "${ghcr_refs[@]}"; do
  if (( dry_run )); then
    echo "+ docker push $ref"
  else
    docker push "$ref"
  fi
done

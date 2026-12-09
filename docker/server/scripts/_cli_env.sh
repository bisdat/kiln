# SPDX-License-Identifier: MIT
# Shared shell environment + privilege-drop helper for CLI wrappers (docker exec).

PUID="${PUID:-1000}"
PGID="${PGID:-1000}"
export DATA_DIR="${DATA_DIR:-/data}"
export SERVER_DIR="${SERVER_DIR:-$DATA_DIR/server}"
export MODS_DIR="${MODS_DIR:-$DATA_DIR/mods}"
export CONFIG_DIR="${CONFIG_DIR:-$DATA_DIR/config}"
export BACKUP_DIR="${BACKUP_DIR:-$DATA_DIR/backups}"
export PREFIX_DIR="${PREFIX_DIR:-$DATA_DIR/prefix}"
export STATE_DIR="${STATE_DIR:-$DATA_DIR/state}"

export HOME="$STATE_DIR/home"
export XDG_CONFIG_HOME="${XDG_CONFIG_HOME:-$STATE_DIR/xdg/config}"
export XDG_DATA_HOME="${XDG_DATA_HOME:-$STATE_DIR/xdg/data}"
export XDG_CACHE_HOME="${XDG_CACHE_HOME:-$STATE_DIR/xdg/cache}"
export PYTHONPATH="/opt/kiln/docker${PYTHONPATH:+:$PYTHONPATH}"

exec_as_kiln() {
  if [[ $(id -u) -eq 0 ]]; then
    if [[ $PUID == "0" || $PGID == "0" ]]; then
      echo "Refusing to run as root (PUID=$PUID PGID=$PGID)" >&2
      exit 1
    fi
    exec gosu "${PUID}:${PGID}" "$@"
  fi
  exec "$@"
}

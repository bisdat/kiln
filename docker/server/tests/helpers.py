# SPDX-License-Identifier: MIT
"""Shared test utilities for docker/server unit and integration tests."""

from __future__ import annotations

import json
import sys
import zipfile
from pathlib import Path
from typing import Any

SCRIPTS_DIR = Path(__file__).resolve().parent.parent / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))


def make_env_for_root(root: Path, **extra: str) -> dict[str, str]:
    env = {
        "DATA_DIR": str(root),
        "SERVER_DIR": str(root / "server"),
        "MODS_DIR": str(root / "mods"),
        "CONFIG_DIR": str(root / "config"),
        "BACKUP_DIR": str(root / "backups"),
        "PREFIX_DIR": str(root / "prefix"),
        "STATE_DIR": str(root / "state"),
        "XDG_CONFIG_HOME": str(root / "state" / "xdg" / "config"),
    }
    for sub in ("server", "mods", "config", "backups", "prefix", "state"):
        (root / sub).mkdir(parents=True, exist_ok=True)
    env.update(extra)
    return env


def make_runtime_zip(path: Path, version: str, server_steam_builds: list[str]) -> Path:
    core = version.split("+", 1)[0]
    manifest: dict[str, Any] = {
        "format": 1,
        "kiln": core,
        "version": version,
        "builds": {
            "server": [
                {"steamBuild": bid, "sha256": "0" * 64, "verified": True}
                for bid in server_steam_builds
            ]
        },
    }
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, "w") as zf:
        zf.writestr("kiln-runtime.json", json.dumps(manifest))
        zf.writestr("dinput8.dll", b"stub-dinput8")
    return path

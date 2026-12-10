# SPDX-License-Identifier: MIT
"""Opt-in Kilnwarden web admin panel provisioning, updates, and credential management."""

from __future__ import annotations

import base64
import copy
import hashlib
import os
import re
import secrets
import tempfile
import zipfile
from pathlib import Path
from typing import Any

from .common import (
    env_bool,
    env_int,
    env_str,
    http_download_file,
    http_get_json,
    log_info,
    log_warn,
    now_utc_iso,
    read_json_optional,
    sha256_bytes,
    sha256_file,
    write_bytes_atomic,
    write_json_atomic,
    write_text_atomic,
)
from .mods_sync import inspect_zip_entries

KILNWARDEN_RELEASES_API = "https://api.github.com/repos/frostdev-ops/kilnwarden/releases"
ACCOUNT_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{2,31}$")
PBKDF2_ITERATIONS = 600_000


def pbkdf2_hash_password(password: str, iterations: int = PBKDF2_ITERATIONS) -> str:
    """Hash password in Kilnwarden's exact PBKDF2-HMAC-SHA256 format."""
    pw_bytes = password.encode("utf-8")
    if len(pw_bytes) > 1024:
        raise ValueError("KILNWARDEN_PASSWORD exceeds 1024 UTF-8 bytes")
    salt = secrets.token_bytes(16)
    dk = hashlib.pbkdf2_hmac("sha256", pw_bytes, salt, iterations, dklen=32)
    return (
        f"pbkdf2-sha256${iterations}$"
        f"{base64.b64encode(salt).decode('ascii')}$"
        f"{base64.b64encode(dk).decode('ascii')}"
    )


def verify_pbkdf2_password(password: str, stored: str) -> bool:
    parts = stored.split("$")
    if len(parts) != 4 or parts[0] != "pbkdf2-sha256":
        return False
    iterations = int(parts[1])
    salt = base64.b64decode(parts[2])
    expected = base64.b64decode(parts[3])
    got = hashlib.pbkdf2_hmac("sha256", password.encode("utf-8"), salt, iterations, dklen=len(expected))
    return secrets.compare_digest(got, expected)


def _select_release_asset(release: dict[str, Any], edition: str) -> tuple[str, str, str]:
    """Return (version, asset_name, download_url) from a GitHub release object."""
    tag = str(release.get("tag_name") or "").strip()
    version = tag.lstrip("v")
    if not version:
        raise ValueError("Kilnwarden release missing tag_name")
    assets = release.get("assets") or []
    wanted_names = (
        [f"kilnwarden-{version}-nexus.zip", f"kilnwarden-{version}.zip", f"kilnwarden-{version}-nexus.kiln", f"kilnwarden-{version}.kiln"]
        if edition == "nexus"
        else [f"kilnwarden-{version}.zip", f"kilnwarden-{version}.kiln"]
    )
    for wanted in wanted_names:
        for asset in assets:
            if asset.get("name") == wanted and asset.get("browser_download_url"):
                return version, wanted, str(asset["browser_download_url"])
    for ext in (".zip", ".kiln"):
        for asset in assets:
            name = str(asset.get("name") or "")
            if name.endswith(ext) and ((edition == "nexus") == ("-nexus" in name)) and asset.get("browser_download_url"):
                return version, name, str(asset["browser_download_url"])
    raise ValueError(f"No matching Kilnwarden {edition} release asset in tag {tag}")


def resolve_kilnwarden_release(version_spec: str = "latest", edition: str = "github") -> tuple[str, str, str]:
    spec = (version_spec or "latest").strip()
    if spec.lower() == "latest":
        url = f"{KILNWARDEN_RELEASES_API}/latest"
    else:
        tag = spec if spec.startswith("v") else f"v{spec}"
        url = f"{KILNWARDEN_RELEASES_API}/tags/{tag}"
    release = http_get_json(url, max_bytes=2 * 1024 * 1024)
    return _select_release_asset(release, edition)


def _extract_kiln_from_release_zip(zip_path: Path) -> tuple[str, bytes]:
    entries = inspect_zip_entries(zip_path)
    kiln_entries = [rel for _, rel in entries if rel.lower().endswith(".kiln")]
    if len(kiln_entries) != 1:
        raise ValueError(f"{zip_path.name}: expected exactly one .kiln file, found {kiln_entries!r}")
    entry_rel = kiln_entries[0]
    with zipfile.ZipFile(zip_path, "r") as zf:
        data = zf.read(entry_rel)
    with tempfile.NamedTemporaryFile(suffix=".kiln", dir=str(zip_path.parent)) as tmp:
        tmp.write(data)
        tmp.flush()
        inspect_zip_entries(Path(tmp.name))
    return Path(entry_rel).name, data


def _configure_settings(data_dir: Path, query_port: int, env: dict[str, str]) -> None:
    settings_path = data_dir / "settings.json"
    existing = read_json_optional(settings_path)
    settings: dict[str, Any] = copy.deepcopy(existing) if isinstance(existing, dict) else {"format": 1}
    settings.setdefault("format", 1)

    # Env vars override only when set; otherwise keep a hand-edited settings.json value.
    bind_env = env_str("KILNWARDEN_BIND", "", env).strip()
    cur_bind = settings.get("bind")
    if bind_env:
        bind = bind_env
    elif isinstance(cur_bind, str) and cur_bind.strip():
        bind = cur_bind.strip()
    else:
        bind = "0.0.0.0"
    cur_port = settings.get("port")
    if env_str("KILNWARDEN_PORT", "", env).strip():
        port = env_int("KILNWARDEN_PORT", 8080, env, minimum=1, maximum=65535)
    elif isinstance(cur_port, int) and not isinstance(cur_port, bool) and 1 <= cur_port <= 65535:
        port = cur_port
    else:
        port = 8080
    if port == query_port:
        log_warn(f"KILNWARDEN_PORT ({port}) matches QUERY_PORT; choose a separate TCP port")

    settings["bind"] = bind
    settings["port"] = port
    settings.setdefault("remoteSetup", True)

    allowed_raw = env_str("KILNWARDEN_ALLOWED_HOSTS", "", env).strip()
    if allowed_raw:
        extra = [h.strip().lower() for h in allowed_raw.split(",") if h.strip()]
        cur = [str(x).lower() for x in settings.get("allowedHosts") or []]
        for h in extra:
            if h not in cur:
                cur.append(h)
        settings["allowedHosts"] = cur

    tls = settings.get("tls")
    if not isinstance(tls, dict):
        tls = {"mode": "self-signed", "engine": "auto"}
    tls_mode = env_str("KILNWARDEN_TLS_MODE", "", env).strip().lower()
    if tls_mode:
        if tls_mode not in ("self-signed", "file", "off", "acme"):
            raise ValueError(f"KILNWARDEN_TLS_MODE must be self-signed, file, off, or acme, got {tls_mode!r}")
        tls["mode"] = tls_mode
    cert_file = env_str("KILNWARDEN_TLS_CERT", "", env).strip()
    key_file = env_str("KILNWARDEN_TLS_KEY", "", env).strip()
    if cert_file:
        tls["certFile"] = cert_file
    if key_file:
        tls["keyFile"] = key_file
    settings["tls"] = tls

    if env_str("KILNWARDEN_REVERSE_PROXY", "", env).strip():
        rp = settings.get("reverseProxy")
        if not isinstance(rp, dict):
            rp = {"enabled": False, "trustedProxies": ["127.0.0.1", "::1"]}
        rp["enabled"] = env_bool("KILNWARDEN_REVERSE_PROXY", False, env)
        proxies_raw = env_str("KILNWARDEN_TRUSTED_PROXIES", "", env).strip()
        if proxies_raw:
            rp["trustedProxies"] = [x.strip() for x in proxies_raw.split(",") if x.strip()]
        settings["reverseProxy"] = rp

    if tls.get("mode") == "file" and (not tls.get("certFile") or not tls.get("keyFile")):
        raise ValueError("KILNWARDEN_TLS_MODE=file requires KILNWARDEN_TLS_CERT and KILNWARDEN_TLS_KEY")

    rp_enabled = isinstance(settings.get("reverseProxy"), dict) and bool(settings["reverseProxy"].get("enabled"))
    if tls.get("mode") == "off" and bind not in ("127.0.0.1", "::1", "localhost") and not rp_enabled:
        log_warn(
            "KILNWARDEN_TLS_MODE=off with public bind requires KILNWARDEN_REVERSE_PROXY=true; "
            "otherwise Kilnwarden falls back to 127.0.0.1"
        )

    if existing != settings:
        write_json_atomic(settings_path, settings, mode=0o644)
        log_info(f"Configured Kilnwarden listener at {bind}:{port} ({settings_path})")


def _configure_owner_account(
    data_dir: Path,
    state_dir: Path,
    state: dict[str, Any],
    env: dict[str, str],
) -> dict[str, Any]:
    accounts_path = data_dir / "accounts.json"
    password_file = state_dir / "kilnwarden-password.txt"

    username = (
        env_str("KILNWARDEN_USERNAME", "", env).strip()
        or env_str("KILNWARDEN_ADMIN_USER", "", env).strip()
        or "admin"
    )
    if not ACCOUNT_NAME_RE.fullmatch(username):
        raise ValueError(
            f"KILNWARDEN_USERNAME {username!r} must be 3..32 chars [A-Za-z0-9._-] starting with letter or digit"
        )

    explicit_pw = env.get("KILNWARDEN_PASSWORD")
    explicit_pw_set = explicit_pw is not None and explicit_pw != ""
    generated_now = False

    if explicit_pw_set:
        password = explicit_pw
    elif password_file.is_file() and password_file.read_text(encoding="utf-8").strip():
        password = password_file.read_text(encoding="utf-8").strip()
    else:
        password = secrets.token_urlsafe(18)
        write_text_atomic(password_file, password + "\n", mode=0o600)
        generated_now = True

    accounts_doc = read_json_optional(accounts_path)
    if accounts_doc is None:
        now = now_utc_iso()
        accounts_doc = {
            "format": 1,
            "accounts": [
                {
                    "id": f"u-{secrets.token_hex(8)}",
                    "name": username,
                    "passwordHash": pbkdf2_hash_password(password),
                    "roles": ["owner"],
                    "disabled": False,
                    "mustChangePassword": False,
                    "totpSecret": None,
                    "totpLastStep": 0,
                    "pendingTotpSecret": None,
                    "pendingTotpAt": None,
                    "recoveryCodes": [],
                    "credentialStamp": 1,
                    "privilegeStamp": 1,
                    "primary": True,
                    "links": {},
                    "synced": {},
                    "created": now,
                    "updated": now,
                    "lastSignIn": None,
                    "createdBy": "kiln-docker",
                }
            ],
        }
        write_json_atomic(accounts_path, accounts_doc, mode=0o600)
        if generated_now:
            log_info(
                f"Kilnwarden owner account '{username}' created with generated password: {password} "
                f"(saved to {password_file})"
            )
        else:
            log_info(f"Kilnwarden owner account '{username}' created")
        if explicit_pw_set:
            state["lastEnvPasswordSha256"] = sha256_bytes(password.encode("utf-8"))
        return state

    if not isinstance(accounts_doc, dict) or accounts_doc.get("format") != 1:
        raise ValueError(f"{accounts_path}: unsupported accounts.json format")

    accounts = accounts_doc.get("accounts")
    if not isinstance(accounts, list):
        raise ValueError(f"{accounts_path}: missing accounts list")

    has_owner = any(
        isinstance(a, dict) and "owner" in (a.get("roles") or []) and not a.get("disabled")
        for a in accounts
    )
    if not has_owner:
        now = now_utc_iso()
        accounts.append(
            {
                "id": f"u-{secrets.token_hex(8)}",
                "name": username,
                "passwordHash": pbkdf2_hash_password(password),
                "roles": ["owner"],
                "disabled": False,
                "mustChangePassword": False,
                "totpSecret": None,
                "totpLastStep": 0,
                "pendingTotpSecret": None,
                "pendingTotpAt": None,
                "recoveryCodes": [],
                "credentialStamp": 1,
                "privilegeStamp": 1,
                "primary": True,
                "links": {},
                "synced": {},
                "created": now,
                "updated": now,
                "lastSignIn": None,
                "createdBy": "kiln-docker",
            }
        )
        write_json_atomic(accounts_path, accounts_doc, mode=0o600)
        if generated_now:
            log_info(
                f"Kilnwarden owner account '{username}' created with generated password: {password} "
                f"(saved to {password_file})"
            )
        else:
            log_info(f"Kilnwarden owner account '{username}' created")
    elif explicit_pw_set:
        pw_sha = sha256_bytes(password.encode("utf-8"))
        if state.get("lastEnvPasswordSha256") != pw_sha:
            owners = [
                a for a in accounts
                if isinstance(a, dict) and "owner" in (a.get("roles") or []) and not a.get("disabled")
            ]
            target = next((a for a in owners if a.get("primary")), owners[0])
            target["passwordHash"] = pbkdf2_hash_password(password)
            target["credentialStamp"] = int(target.get("credentialStamp") or 0) + 1
            target["updated"] = now_utc_iso()
            write_json_atomic(accounts_path, accounts_doc, mode=0o600)
            state["lastEnvPasswordSha256"] = pw_sha
            log_info(f"Updated Kilnwarden owner account '{target.get('name')}' password from KILNWARDEN_PASSWORD")
    else:
        if password_file.is_file():
            log_info(f"Kilnwarden owner account ready (generated password stored in {password_file})")

    return state


def sync_kilnwarden(
    server_dir: Path,
    state_dir: Path,
    query_port: int = 15637,
    environ: dict[str, str] | None = None,
    release_resolver: Any = None,
) -> dict[str, Any]:
    """Install/update or disable Kilnwarden according to KILNWARDEN_ENABLED."""
    env = os.environ if environ is None else environ
    enabled = env_bool("KILNWARDEN_ENABLED", False, env)
    state_file = state_dir / "kilnwarden-state.json"
    state = read_json_optional(state_file) or {"format": 1}
    mods_root = server_dir / "kiln" / "mods"

    if not enabled:
        managed_rel = state.get("managedModRel")
        if managed_rel:
            old_mod = server_dir / managed_rel
            if old_mod.is_file():
                old_mod.unlink()
                log_info(f"Removed managed Kilnwarden package {managed_rel} (KILNWARDEN_ENABLED=false)")
            state["managedModRel"] = None
            write_json_atomic(state_file, state)
        return {"enabled": False}

    version_spec = env_str("KILNWARDEN_VERSION", "latest", env).strip() or "latest"
    edition = env_str("KILNWARDEN_EDITION", "github", env).strip().lower()
    if edition not in ("github", "nexus"):
        raise ValueError(f"KILNWARDEN_EDITION must be github or nexus, got {edition!r}")

    mods_root.mkdir(parents=True, exist_ok=True)
    legacy_dir = mods_root / "kilnwarden"
    if legacy_dir.is_dir():
        log_warn(
            f"Legacy folder {legacy_dir} exists; Kiln loads folders before .kiln packages. "
            "Remove it if you want the managed .kiln package to load."
        )

    resolver = release_resolver or resolve_kilnwarden_release
    managed_rel = state.get("managedModRel")
    installed_ver = state.get("version")
    installed_edition = state.get("edition")

    try:
        target_ver, asset_name, dl_url = resolver(version_spec, edition)
        need_download = (
            target_ver != installed_ver
            or (installed_edition is not None and installed_edition != edition)
            or not managed_rel
            or not (server_dir / managed_rel).is_file()
        )
        if need_download:
            dl_dir = state_dir / "kilnwarden"
            dl_dir.mkdir(parents=True, exist_ok=True)
            asset_path = dl_dir / asset_name
            log_info(f"Downloading Kilnwarden {target_ver} ({asset_name})...")
            asset_sha, _ = http_download_file(dl_url, asset_path, max_bytes=128 * 1024 * 1024)
            if asset_name.lower().endswith(".kiln"):
                inspect_zip_entries(asset_path)
                kiln_name = asset_name
                kiln_bytes = asset_path.read_bytes()
            else:
                kiln_name, kiln_bytes = _extract_kiln_from_release_zip(asset_path)
            new_rel = f"kiln/mods/{kiln_name}"
            if managed_rel and managed_rel != new_rel:
                old_path = server_dir / managed_rel
                if old_path.is_file():
                    old_path.unlink()
            write_bytes_atomic(server_dir / new_rel, kiln_bytes, mode=0o644)
            managed_rel = new_rel
            state["version"] = target_ver
            state["edition"] = edition
            state["zipSha256"] = asset_sha
            state["managedModRel"] = managed_rel
            log_info(f"Installed Kilnwarden {target_ver} -> {new_rel}")
        else:
            log_info(f"Kilnwarden {installed_ver} is up to date ({managed_rel})")
    except Exception as exc:
        if managed_rel and (server_dir / managed_rel).is_file():
            log_warn(f"Could not check/update Kilnwarden ({exc}); keeping installed {managed_rel}")
        else:
            raise RuntimeError(f"Failed to install Kilnwarden: {exc}") from exc

    kw_data_dir = server_dir / "kiln" / "data" / "kilnwarden"
    kw_data_dir.mkdir(parents=True, exist_ok=True)
    _configure_settings(kw_data_dir, query_port=query_port, env=env)
    state = _configure_owner_account(kw_data_dir, state_dir=state_dir, state=state, env=env)
    write_json_atomic(state_file, state)
    return {
        "enabled": True,
        "version": state.get("version"),
        "managedModRel": state.get("managedModRel"),
    }

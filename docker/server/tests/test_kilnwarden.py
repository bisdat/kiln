# SPDX-License-Identifier: MIT
"""Tests for opt-in Kilnwarden installation, settings, random password persistence, and cleanup."""

from __future__ import annotations

import json
import stat
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

import helpers  # noqa: F401
from helpers import make_env_for_root

from kiln_docker import kilnwarden


class KilnwardenTests(unittest.TestCase):
    def _make_kw_zip(self, dest: Path, ver: str) -> tuple[str, int]:
        inner_kiln = dest.parent / f".tmp-{ver}.kiln"
        with zipfile.ZipFile(inner_kiln, "w") as kzf:
            kzf.writestr("kiln.mod.json", json.dumps({"id": "kilnwarden", "version": ver}))
            kzf.writestr("Kilnwarden.dll", b"MZ-kw")
        with zipfile.ZipFile(dest, "w") as zf:
            zf.write(inner_kiln, arcname=f"kilnwarden-{ver}.kiln")
        inner_kiln.unlink()
        return kilnwarden.sha256_file(dest), dest.stat().st_size

    def test_disabled_by_default_and_cleans_previously_managed(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(root, KILNWARDEN_ENABLED="false")
            kw_mod = root / "server" / "kiln" / "mods" / "kilnwarden-0.3.1.kiln"
            kw_mod.parent.mkdir(parents=True, exist_ok=True)
            kw_mod.write_bytes(b"kw")
            (root / "state" / "kilnwarden-state.json").write_text(
                json.dumps({"format": 1, "version": "0.3.1", "managedModRel": "kiln/mods/kilnwarden-0.3.1.kiln"})
            )
            res = kilnwarden.sync_kilnwarden(root / "server", root / "state", environ=env)
            self.assertFalse(res["enabled"])
            self.assertFalse(kw_mod.exists())

    def test_enabled_installs_writes_settings_and_persists_random_owner_password(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(
                root,
                KILNWARDEN_ENABLED="true",
                KILNWARDEN_PORT="8090",
                KILNWARDEN_BIND="0.0.0.0",
                KILNWARDEN_ADMIN_USER="opsadmin",
            )
            src_zip = root / "src-kilnwarden.zip"
            sha, size = self._make_kw_zip(src_zip, "0.3.1")

            def fake_download(_url: str, dest: Path, **_kw: object) -> tuple[str, int]:
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(src_zip.read_bytes())
                return sha, size

            with mock.patch.object(kilnwarden, "http_download_file", side_effect=fake_download):
                res = kilnwarden.sync_kilnwarden(
                    root / "server",
                    root / "state",
                    query_port=15637,
                    environ=env,
                    release_resolver=lambda _v, _e: ("0.3.1", "kilnwarden-0.3.1.zip", "https://example.invalid/kw.zip"),
                )

            self.assertTrue(res["enabled"])
            self.assertEqual(res["version"], "0.3.1")
            self.assertTrue((root / "server" / "kiln" / "mods" / "kilnwarden-0.3.1.kiln").is_file())

            settings_doc = json.loads((root / "server" / "kiln" / "data" / "kilnwarden" / "settings.json").read_text())
            self.assertEqual(settings_doc["port"], 8090)
            self.assertEqual(settings_doc["bind"], "0.0.0.0")
            self.assertEqual(settings_doc["format"], 1)

            pw_file = root / "state" / "kilnwarden-password.txt"
            self.assertTrue(pw_file.is_file())
            self.assertEqual(stat.S_IMODE(pw_file.stat().st_mode), 0o600)
            generated_pw = pw_file.read_text().strip()
            self.assertGreaterEqual(len(generated_pw), 20)

            accounts_path = root / "server" / "kiln" / "data" / "kilnwarden" / "accounts.json"
            accounts_doc = json.loads(accounts_path.read_text())
            acct = accounts_doc["accounts"][0]
            self.assertEqual(acct["name"], "opsadmin")
            self.assertEqual(acct["roles"], ["owner"])
            self.assertTrue(kilnwarden.verify_pbkdf2_password(generated_pw, acct["passwordHash"]))

            # Second sync preserves existing accounts & adds secondary account untouched
            accounts_doc["accounts"].append({"name": "modder", "roles": ["admin"]})
            accounts_path.write_text(json.dumps(accounts_doc))

            with mock.patch.object(kilnwarden, "http_download_file", side_effect=AssertionError("should not redownload")):
                kilnwarden.sync_kilnwarden(
                    root / "server",
                    root / "state",
                    query_port=15637,
                    environ=env,
                    release_resolver=lambda _v, _e: ("0.3.1", "kilnwarden-0.3.1.zip", "https://example.invalid/kw.zip"),
                )
            accounts_after = json.loads(accounts_path.read_text())
            self.assertEqual(len(accounts_after["accounts"]), 2)
            self.assertTrue(kilnwarden.verify_pbkdf2_password(generated_pw, accounts_after["accounts"][0]["passwordHash"]))

            # Explicit KILNWARDEN_PASSWORD updates owner hash cleanly without deleting modder account
            env_new_pw = {**env, "KILNWARDEN_PASSWORD": "CustomStrongPassword!23"}
            kilnwarden.sync_kilnwarden(
                root / "server",
                root / "state",
                query_port=15637,
                environ=env_new_pw,
                release_resolver=lambda _v, _e: ("0.3.1", "kilnwarden-0.3.1.zip", "https://example.invalid/kw.zip"),
            )
            accounts_pw = json.loads(accounts_path.read_text())
            self.assertEqual(len(accounts_pw["accounts"]), 2)
            self.assertTrue(
                kilnwarden.verify_pbkdf2_password("CustomStrongPassword!23", accounts_pw["accounts"][0]["passwordHash"])
            )

    def test_edition_switch_direct_kiln_asset_and_tls_validation(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(
                root,
                KILNWARDEN_ENABLED="true",
                KILNWARDEN_EDITION="github",
                KILNWARDEN_PASSWORD="StrongPassword123!",
            )
            src_zip = root / "kw-github.zip"
            sha_gh, size_gh = self._make_kw_zip(src_zip, "0.3.1")
            nexus_kiln = root / "kw-nexus.kiln"
            with zipfile.ZipFile(nexus_kiln, "w") as zf:
                zf.writestr("kiln.mod.json", json.dumps({"id": "kilnwarden", "version": "0.3.1"}))
            sha_nx = kilnwarden.sha256_file(nexus_kiln)
            size_nx = nexus_kiln.stat().st_size

            downloads: list[str] = []

            def fake_dl(url: str, dest: Path, **_kw: object) -> tuple[str, int]:
                downloads.append(url)
                dest.parent.mkdir(parents=True, exist_ok=True)
                if "nexus" in url:
                    dest.write_bytes(nexus_kiln.read_bytes())
                    return sha_nx, size_nx
                dest.write_bytes(src_zip.read_bytes())
                return sha_gh, size_gh

            def resolver(_v: str, ed: str) -> tuple[str, str, str]:
                if ed == "nexus":
                    return ("0.3.1", "kilnwarden-0.3.1-nexus.kiln", "https://example.invalid/kw-nexus.kiln")
                return ("0.3.1", "kilnwarden-0.3.1.zip", "https://example.invalid/kw-github.zip")

            with mock.patch.object(kilnwarden, "http_download_file", side_effect=fake_dl):
                res1 = kilnwarden.sync_kilnwarden(root / "server", root / "state", environ=env, release_resolver=resolver)
                self.assertEqual(res1["managedModRel"], "kiln/mods/kilnwarden-0.3.1.kiln")

                # Switching edition on same version must re-download the new edition artifact
                env_nexus = {**env, "KILNWARDEN_EDITION": "nexus"}
                res2 = kilnwarden.sync_kilnwarden(
                    root / "server", root / "state", environ=env_nexus, release_resolver=resolver
                )
                self.assertEqual(res2["managedModRel"], "kiln/mods/kilnwarden-0.3.1-nexus.kiln")
                self.assertFalse((root / "server" / "kiln" / "mods" / "kilnwarden-0.3.1.kiln").exists())
                self.assertTrue((root / "server" / "kiln" / "mods" / "kilnwarden-0.3.1-nexus.kiln").is_file())
                self.assertEqual(len(downloads), 2)

            # TLS mode=file without cert/key fails cleanly instead of silently triggering SettingsRules fallback
            bad_tls_env = {**env, "KILNWARDEN_TLS_MODE": "file"}
            with self.assertRaises(ValueError):
                kilnwarden.sync_kilnwarden(root / "server", root / "state", environ=bad_tls_env, release_resolver=resolver)

    def test_reverse_proxy_trusted_proxies_and_allowed_hosts_settings(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            data_dir = root / "server" / "kiln" / "data" / "kilnwarden"
            data_dir.mkdir(parents=True, exist_ok=True)
            settings_path = data_dir / "settings.json"
            settings_path.write_text(json.dumps({"format": 1, "allowedHosts": ["existing.example.com"]}))

            # KILNWARDEN_TRUSTED_PROXIES alone (without KILNWARDEN_REVERSE_PROXY) does not create reverseProxy
            kilnwarden._configure_settings(
                data_dir,
                query_port=15637,
                env={
                    "KILNWARDEN_TRUSTED_PROXIES": "172.18.0.0/16",
                    "KILNWARDEN_ALLOWED_HOSTS": "Panel.Example.COM, existing.example.com, admin.example.org",
                },
            )
            doc1 = json.loads(settings_path.read_text())
            self.assertNotIn("reverseProxy", doc1)
            self.assertEqual(
                doc1["allowedHosts"],
                ["existing.example.com", "panel.example.com", "admin.example.org"],
            )

            # With KILNWARDEN_REVERSE_PROXY=true and no KILNWARDEN_TRUSTED_PROXIES, defaults to loopback
            kilnwarden._configure_settings(
                data_dir,
                query_port=15637,
                env={
                    "KILNWARDEN_TLS_MODE": "off",
                    "KILNWARDEN_REVERSE_PROXY": "true",
                },
            )
            doc2 = json.loads(settings_path.read_text())
            self.assertEqual(doc2["tls"]["mode"], "off")
            self.assertEqual(
                doc2["reverseProxy"],
                {"enabled": True, "trustedProxies": ["127.0.0.1", "::1"]},
            )

            # Explicit KILNWARDEN_TRUSTED_PROXIES replaces trustedProxies with comma-separated IPs/CIDRs
            kilnwarden._configure_settings(
                data_dir,
                query_port=15637,
                env={
                    "KILNWARDEN_TLS_MODE": "off",
                    "KILNWARDEN_REVERSE_PROXY": "true",
                    "KILNWARDEN_TRUSTED_PROXIES": "127.0.0.1, ::1, 172.20.0.0/24, fd00::/8",
                },
            )
            doc3 = json.loads(settings_path.read_text())
            self.assertEqual(
                doc3["reverseProxy"],
                {"enabled": True, "trustedProxies": ["127.0.0.1", "::1", "172.20.0.0/24", "fd00::/8"]},
            )

    def test_settings_hand_edits_kept_unless_env_set(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            data_dir = Path(td)
            settings_path = data_dir / "settings.json"
            hand = {
                "format": 1,
                "bind": "127.0.0.1",
                "port": 9090,
                "remoteSetup": False,
                "tls": {"mode": "file", "engine": "auto", "certFile": "/c.pem", "keyFile": "/k.pem"},
                "reverseProxy": {"enabled": True, "trustedProxies": ["10.0.0.0/8"]},
                "allowedHosts": ["panel.example.com"],
            }
            settings_path.write_text(json.dumps(hand))

            # No env vars set: nothing the user edited by hand changes.
            kilnwarden._configure_settings(data_dir, query_port=15637, env={})
            self.assertEqual(json.loads(settings_path.read_text()), hand)

            # Set env vars win over the file on the next start.
            kilnwarden._configure_settings(
                data_dir,
                query_port=15637,
                env={"KILNWARDEN_BIND": "0.0.0.0", "KILNWARDEN_PORT": "8081", "KILNWARDEN_TLS_MODE": "self-signed",
                     "KILNWARDEN_REVERSE_PROXY": "false"},
            )
            doc = json.loads(settings_path.read_text())
            self.assertEqual(doc["bind"], "0.0.0.0")
            self.assertEqual(doc["port"], 8081)
            self.assertEqual(doc["tls"]["mode"], "self-signed")
            self.assertFalse(doc["reverseProxy"]["enabled"])
            self.assertEqual(doc["reverseProxy"]["trustedProxies"], ["10.0.0.0/8"])
            self.assertFalse(doc["remoteSetup"])


if __name__ == "__main__":
    unittest.main()

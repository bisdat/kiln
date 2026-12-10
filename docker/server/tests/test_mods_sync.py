# SPDX-License-Identifier: MIT
"""Tests for /data/mods safe sync, zip security guards, Crucible parsing, and modpacks."""

from __future__ import annotations

import base64
import hashlib
import json
import os
import shutil
import stat
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

import helpers  # noqa: F401
from helpers import make_env_for_root

from kiln_docker import mods_sync


class ModsSyncTests(unittest.TestCase):
    def test_sync_all_mod_formats_removal_and_protected_dests(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            server_dir = root / "server"
            mods_dir = root / "mods"
            state_dir = root / "state"
            server_dir.mkdir(parents=True)
            mods_dir.mkdir(parents=True)
            state_dir.mkdir(parents=True)

            # Protected Kilnwarden .kiln already managed separately
            kw_path = server_dir / "kiln" / "mods" / "kilnwarden-0.3.1.kiln"
            kw_path.parent.mkdir(parents=True)
            kw_path.write_bytes(b"kw-pkg")

            # 1. Direct .kiln file (real zip archive with kiln.mod.json)
            with zipfile.ZipFile(mods_dir / "coolmod.kiln", "w") as zf:
                zf.writestr("kiln.mod.json", '{"id":"coolmod"}')
                zf.writestr("CoolMod.dll", b"MZ")

            # 2. Zip wrapping a nested .kiln
            inner_kiln = root / "inner.kiln"
            with zipfile.ZipFile(inner_kiln, "w") as kzf:
                kzf.writestr("kiln.mod.json", '{"id":"inner"}')
            wrapped_zip = mods_dir / "wrapped.zip"
            with zipfile.ZipFile(wrapped_zip, "w") as zf:
                zf.write(inner_kiln, arcname="Wrapped/inner.kiln")

            # 3. Unpacked EMF folder
            emf_dir = mods_dir / "my-emf-mod"
            emf_dir.mkdir()
            (emf_dir / "mod.json").write_text(json.dumps({"name": "MyEMF", "loader": "emf"}))
            (emf_dir / "main.lua").write_text("return {}\n")

            # 4. Explicit subfolder plugins -> kiln/plugins
            (mods_dir / "plugins").mkdir()
            (mods_dir / "plugins" / "helper.dll").write_bytes(b"MZ-dll")

            # 5. Zip containing kiln.mod.json with single top folder stripped
            kzip = mods_dir / "kmod-archive.zip"
            with zipfile.ZipFile(kzip, "w") as zf:
                zf.writestr("FancyMod/kiln.mod.json", '{"id":"fancy"}')
                zf.writestr("FancyMod/Fancy.dll", b"MZ")

            res = mods_sync.sync_mods_directory(
                server_dir, mods_dir, state_dir, protected_dests={"kiln/mods/kilnwarden-0.3.1.kiln"}
            )
            self.assertEqual(len(res["synced"]), 5)
            self.assertTrue((server_dir / "kiln" / "mods" / "coolmod.kiln").is_file())
            self.assertTrue((server_dir / "kiln" / "mods" / "inner.kiln").is_file())
            self.assertTrue((server_dir / "emf" / "mods" / "my-emf-mod" / "mod.json").is_file())
            self.assertTrue((server_dir / "kiln" / "plugins" / "helper.dll").is_file())
            self.assertTrue((server_dir / "kiln" / "mods" / "FancyMod" / "Fancy.dll").is_file())

            # Remove coolmod.kiln & my-emf-mod from /data/mods; protected Kilnwarden must stay
            (mods_dir / "coolmod.kiln").unlink()
            (emf_dir / "mod.json").unlink()
            (emf_dir / "main.lua").unlink()
            emf_dir.rmdir()

            res2 = mods_sync.sync_mods_directory(
                server_dir, mods_dir, state_dir, protected_dests={"kiln/mods/kilnwarden-0.3.1.kiln"}
            )
            self.assertIn("kiln/mods/coolmod.kiln", res2["removed"])
            self.assertIn("emf/mods/my-emf-mod", res2["removed"])
            self.assertFalse((server_dir / "kiln" / "mods" / "coolmod.kiln").exists())
            self.assertFalse((server_dir / "emf" / "mods" / "my-emf-mod").exists())
            self.assertTrue(kw_path.is_file())

    def test_refuses_symlinks_and_zip_traversal(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            server_dir = root / "server"
            mods_dir = root / "mods"
            state_dir = root / "state"
            server_dir.mkdir()
            mods_dir.mkdir()
            state_dir.mkdir()

            outside = root / "outside.txt"
            outside.write_text("outside")
            os.symlink(outside, mods_dir / "evil.kiln")
            with self.assertRaises(ValueError):
                mods_sync.sync_mods_directory(server_dir, mods_dir, state_dir)
            (mods_dir / "evil.kiln").unlink()

            # Zip traversal
            bad_zip = mods_dir / "bad.zip"
            with zipfile.ZipFile(bad_zip, "w") as zf:
                zf.writestr("../escape.txt", b"pwn")
                zf.writestr("kiln.mod.json", "{}")
            with self.assertRaises(ValueError):
                mods_sync.inspect_zip_entries(bad_zip)

            # Symlink inside zip
            sym_zip = mods_dir / "sym.zip"
            with zipfile.ZipFile(sym_zip, "w") as zf:
                zi = zipfile.ZipInfo("link")
                zi.create_system = 3
                zi.external_attr = (stat.S_IFLNK | 0o777) << 16
                zf.writestr(zi, "/etc/passwd")
            with self.assertRaises(ValueError):
                mods_sync.inspect_zip_entries(sym_zip)

    def test_parse_crucible_target_and_local_modpack_sync(self) -> None:
        self.assertEqual(mods_sync.parse_crucible_target("23ABCDEF"), ("code", "23AB-CDEF"))
        self.assertEqual(mods_sync.parse_crucible_target("kiln://crucible/pack/my-pack"), ("pack", "my-pack"))
        self.assertEqual(
            mods_sync.parse_crucible_target("https://frostdev.io/kiln/crucible/p/23AB-CDEF"),
            ("code", "23AB-CDEF"),
        )
        self.assertIsNone(mods_sync.parse_crucible_target("https://example.com/custom.kilnpack"))

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            pack = root / "pack.kilnpack"
            with zipfile.ZipFile(pack, "w") as zf:
                zf.writestr("kiln-modpack.json", "{}")
            env = make_env_for_root(
                root,
                KILN_MODPACK_URL=str(pack),
                KILN_MODPACK_SYNC="on_start",
                KILN_MODPACK_OPTIONAL="extra_hud=on,hardcore=off",
                SERVER_CONFIG_MODE="file",
            )
            calls: list[list[str]] = []

            def fake_run(cmd: list[str], **_kw: object) -> subprocess.CompletedProcess[str]:
                calls.append(cmd)
                return subprocess.CompletedProcess(cmd, 0, "", "")

            res = mods_sync.sync_modpack(
                root / "server", root / "state", kilnctl_bin="/usr/local/bin/kilnctl", environ=env, runner=fake_run
            )
            self.assertEqual(res["status"], "applied")
            self.assertEqual(calls[0][:3], ["/usr/local/bin/kilnctl", "pack", "verify"])
            self.assertIn("--no-settings", calls[1])
            self.assertIn("extra_hud=on", calls[1])
            self.assertIn("hardcore=off", calls[1])

            # Second run with on_start skips unchanged pack
            calls.clear()
            res2 = mods_sync.sync_modpack(
                root / "server", root / "state", kilnctl_bin="/usr/local/bin/kilnctl", environ=env, runner=fake_run
            )
            self.assertEqual(res2["status"], "unchanged")
            self.assertEqual(calls, [])

            # Changing KILN_MODPACK_OPTIONAL invalidates on_start skip cache
            env_changed = {**env, "KILN_MODPACK_OPTIONAL": "extra_hud=off,hardcore=on"}
            res3 = mods_sync.sync_modpack(
                root / "server", root / "state", kilnctl_bin="/usr/local/bin/kilnctl", environ=env_changed, runner=fake_run
            )
            self.assertEqual(res3["status"], "applied")
            self.assertIn("extra_hud=off", calls[1])
            self.assertIn("hardcore=on", calls[1])

    def test_refuses_malicious_nested_kiln_in_zip_and_verifies_ed25519_envelope(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            server_dir = root / "server"
            mods_dir = root / "mods"
            state_dir = root / "state"
            server_dir.mkdir()
            mods_dir.mkdir()
            state_dir.mkdir()

            evil_kiln = root / "evil.kiln"
            with zipfile.ZipFile(evil_kiln, "w") as kzf:
                kzf.writestr("../escape.dll", b"MZ")
            outer_zip = mods_dir / "nested-evil.zip"
            with zipfile.ZipFile(outer_zip, "w") as zf:
                zf.write(evil_kiln, arcname="Wrapper/evil.kiln")

            res = mods_sync.sync_mods_directory(server_dir, mods_dir, state_dir)
            self.assertEqual(len(res["synced"]), 0)
            self.assertEqual(len(res["skipped"]), 1)
            self.assertFalse((server_dir / "kiln" / "mods" / "evil.kiln").exists())

            if shutil.which("openssl"):
                priv = root / "ed25519.pem"
                pub_der = root / "ed25519.der"
                subprocess.run(
                    ["openssl", "genpkey", "-algorithm", "Ed25519", "-out", str(priv)],
                    check=True,
                    capture_output=True,
                )
                subprocess.run(
                    ["openssl", "pkey", "-in", str(priv), "-pubout", "-outform", "DER", "-out", str(pub_der)],
                    check=True,
                    capture_output=True,
                )
                der_bytes = pub_der.read_bytes()
                raw_pub = der_bytes[-32:]
                pub_b64 = base64.b64encode(raw_pub).decode("ascii")
                key_id = hashlib.sha256(raw_pub).hexdigest()[:16]

                payload_bytes = json.dumps({"format": 2, "kind": "pack", "id": "demo", "mods": []}).encode("utf-8")
                pay_file = root / "payload.json"
                sig_file = root / "sig.bin"
                pay_file.write_bytes(payload_bytes)
                subprocess.run(
                    ["openssl", "pkeyutl", "-sign", "-inkey", str(priv), "-rawin", "-in", str(pay_file), "-out", str(sig_file)],
                    check=True,
                    capture_output=True,
                )
                envelope = json.dumps(
                    {
                        "format": 2,
                        "kind": "signed-pack",
                        "alg": "ed25519",
                        "keyId": key_id,
                        "payload": base64.b64encode(payload_bytes).decode("ascii"),
                        "signature": base64.b64encode(sig_file.read_bytes()).decode("ascii"),
                    }
                ).encode("utf-8")
                opened = mods_sync.verify_crucible_envelope(envelope, keys_b64=(pub_b64,))
                self.assertEqual(opened["id"], "demo")

                bad_obj = json.loads(envelope.decode("utf-8"))
                bad_obj["payload"] = base64.b64encode(payload_bytes.replace(b'"demo"', b'"evil"')).decode("ascii")
                bad_env = json.dumps(bad_obj).encode("utf-8")
                with self.assertRaises(ValueError):
                    mods_sync.verify_crucible_envelope(bad_env, keys_b64=(pub_b64,))


if __name__ == "__main__":
    unittest.main()

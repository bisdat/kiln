# SPDX-License-Identifier: MIT
"""Tests for atomic backup creation, manifest accuracy, retention pruning, and safe restore."""

from __future__ import annotations

import json
import subprocess
import tempfile
import unittest
from pathlib import Path

import helpers  # noqa: F401

from kiln_docker import backup


class BackupTests(unittest.TestCase):
    def test_create_backup_archives_savegame_and_kiln_data_and_restores(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            server_dir = root / "server"
            prefix_dir = root / "prefix"
            backup_dir = root / "backups"

            (server_dir / "savegame").mkdir(parents=True)
            (server_dir / "savegame" / "slot1.dat").write_bytes(b"world-state-v1")
            (server_dir / "kiln" / "data" / "kilnwarden").mkdir(parents=True)
            (server_dir / "kiln" / "data" / "kilnwarden" / "notes.json").write_text('{"note":1}')
            (server_dir / "enshrouded_server.exe").write_bytes(b"MZ-stub")
            (server_dir / "steamapps").mkdir(parents=True)
            (server_dir / "steamapps" / "appmanifest_2278520.acf").write_text('"buildid" "23456789"\n')
            (server_dir / "kiln" / ".install.json").write_text(json.dumps({"runtime": {"version": "0.2.0-dev.32.33"}}))

            manifest = backup.create_backup(
                server_dir, prefix_dir, backup_dir, reason="scheduled", compression="gzip", keep=5
            )
            self.assertIsNotNone(manifest)
            assert manifest is not None
            self.assertEqual(manifest["reason"], "scheduled")
            self.assertEqual(manifest["gameBuild"], "23456789")
            self.assertEqual(manifest["kilnVersion"], "0.2.0-dev.32.33")
            self.assertEqual(manifest["paths"], ["savegame", "kiln/data"])

            archive_path = backup_dir / manifest["archive"]
            self.assertTrue(archive_path.is_file())
            self.assertTrue(Path(f"{archive_path}.manifest.json").is_file())

            members = subprocess.check_output(["tar", "-ztf", str(archive_path)], text=True).splitlines()
            self.assertTrue(any(m.endswith("savegame/slot1.dat") for m in members))
            self.assertTrue(any(m.endswith("kiln/data/kilnwarden/notes.json") for m in members))

            # Refuse restore while running
            with self.assertRaises(RuntimeError):
                backup.restore_backup(archive_path, server_dir, prefix_dir, server_running_check=lambda: True)

            # Mutate saves and restore cleanly when stopped
            (server_dir / "savegame" / "slot1.dat").write_bytes(b"corrupted")
            (server_dir / "kiln" / "data" / "kilnwarden" / "notes.json").unlink()
            backup.restore_backup(archive_path, server_dir, prefix_dir, server_running_check=lambda: False)
            self.assertEqual((server_dir / "savegame" / "slot1.dat").read_bytes(), b"world-state-v1")
            self.assertEqual(
                (server_dir / "kiln" / "data" / "kilnwarden" / "notes.json").read_text(), '{"note":1}'
            )

    def test_retention_pruning_keeps_newest_and_ignores_foreign_files(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            backup_dir = Path(td)
            names = [
                "enshrouded-kiln-20261201T000000Z-scheduled.tar.gz",
                "enshrouded-kiln-20261202T000000Z-scheduled.tar.gz",
                "enshrouded-kiln-20261203T000000Z-scheduled.tar.gz",
                "enshrouded-kiln-20261204T000000Z-pre-update.tar.gz",
            ]
            for name in names:
                (backup_dir / name).write_bytes(b"tar")
                (backup_dir / f"{name}.manifest.json").write_text("{}")
            foreign = backup_dir / "my-manual-notes.tar.gz"
            foreign.write_bytes(b"keep-me")

            removed = backup.prune_backups(backup_dir, keep=2)
            self.assertEqual(len(removed), 2)
            remaining = [p.name for p in backup.list_managed_backups(backup_dir)]
            self.assertEqual(
                remaining,
                [
                    "enshrouded-kiln-20261204T000000Z-pre-update.tar.gz",
                    "enshrouded-kiln-20261203T000000Z-scheduled.tar.gz",
                ],
            )
            self.assertFalse((backup_dir / f"{names[0]}.manifest.json").exists())
            self.assertTrue(foreign.is_file())


if __name__ == "__main__":
    unittest.main()

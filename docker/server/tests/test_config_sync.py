# SPDX-License-Identifier: MIT
"""Tests for enshrouded_server.json modes, /data/config sync, and kilnctl instance generation."""

from __future__ import annotations

import json
import os
import tempfile
import unittest
from pathlib import Path

import helpers  # noqa: F401
from helpers import make_env_for_root

from kiln_docker import config_sync


class ConfigSyncTests(unittest.TestCase):
    def test_env_mode_and_game_settings_overrides(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(
                root,
                SERVER_CONFIG_MODE="env",
                SERVER_NAME="My Kiln World",
                SERVER_SLOT_COUNT="24",
                QUERY_PORT="15640",
                SERVER_PASSWORD="secret-friend-pw",
                GAME_SETTINGS_PRESET="Custom",
                GAME_SETTINGS_PLAYER_HEALTH_FACTOR="1.5",
                GAME_SETTINGS_ENABLE_DURABILITY="false",
                GAME_SETTINGS_DAY_TIME_DURATION_MINUTES="45",
            )
            cfg = config_sync.sync_enshrouded_server_json(root / "server", root / "config", root / "state", env)
            self.assertEqual(cfg["name"], "My Kiln World")
            self.assertEqual(cfg["slotCount"], 24)
            self.assertEqual(cfg["queryPort"], 15640)
            self.assertEqual(cfg["gameSettingsPreset"], "Custom")
            self.assertEqual(cfg["gameSettings"]["playerHealthFactor"], 1.5)
            self.assertIs(cfg["gameSettings"]["enableDurability"], False)
            self.assertEqual(cfg["gameSettings"]["dayTimeDuration"], 45 * 60_000_000_000)

            by_name = {g["name"]: g for g in cfg["userGroups"]}
            self.assertEqual(by_name["Friend"]["password"], "secret-friend-pw")

    def test_file_mode_preserves_mounted_json_ignoring_env(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(
                root,
                SERVER_CONFIG_MODE="file",
                SERVER_NAME="Env Ignored Name",
                QUERY_PORT="15999",
            )
            user_cfg = {
                "name": "Mounted Authoritative",
                "queryPort": 15637,
                "slotCount": 8,
                "customField": "keep-me",
            }
            (root / "config" / "enshrouded_server.json").write_text(json.dumps(user_cfg))
            cfg = config_sync.sync_enshrouded_server_json(root / "server", root / "config", root / "state", env)
            self.assertEqual(cfg["name"], "Mounted Authoritative")
            self.assertEqual(cfg["queryPort"], 15637)
            self.assertEqual(cfg["customField"], "keep-me")

    def test_merge_mode_preserves_ingame_edits_unless_user_file_changes(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(root, SERVER_CONFIG_MODE="merge")
            user_path = root / "config" / "enshrouded_server.json"
            srv_path = root / "server" / "enshrouded_server.json"

            user_path.write_text(json.dumps({"name": "Initial", "queryPort": 15637, "slotCount": 12}))
            cfg1 = config_sync.sync_enshrouded_server_json(root / "server", root / "config", root / "state", env)
            self.assertEqual(cfg1["slotCount"], 12)

            # Simulate Kilnwarden/in-game editing server/enshrouded_server.json while /data/config file didn't change
            cfg1["slotCount"] = 20
            cfg1["gameSettings"] = {"weatherFrequency": "Rare"}
            srv_path.write_text(json.dumps(cfg1))

            cfg2 = config_sync.sync_enshrouded_server_json(root / "server", root / "config", root / "state", env)
            self.assertEqual(cfg2["slotCount"], 20)
            self.assertEqual(cfg2["gameSettings"]["weatherFrequency"], "Rare")

            # Now user edits /data/config/enshrouded_server.json + adds env override
            user_path.write_text(json.dumps({"name": "FromFile", "queryPort": 15637, "slotCount": 16}))
            env_override = {**env, "SERVER_SLOT_COUNT": "32"}
            cfg3 = config_sync.sync_enshrouded_server_json(root / "server", root / "config", root / "state", env_override)
            self.assertEqual(cfg3["name"], "FromFile")
            self.assertEqual(cfg3["slotCount"], 32)
            self.assertEqual(cfg3["gameSettings"]["weatherFrequency"], "Rare")

    def test_sync_config_directory_maps_paths_protects_worlds_and_refuses_symlinks(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            server_dir = root / "server"
            config_dir = root / "config"
            state_dir = root / "state"
            config_dir.mkdir(parents=True, exist_ok=True)
            state_dir.mkdir(parents=True, exist_ok=True)
            (server_dir / "kiln" / "data" / "worlds").mkdir(parents=True, exist_ok=True)
            (server_dir / "kiln" / "data" / "worlds" / "world.dat").write_bytes(b"keep-save")

            (config_dir / "enshrouded_server.json").write_text('{"name":"x","queryPort":15637}')
            (config_dir / "kiln.json").write_text('{"policy":"ask"}')
            (config_dir / "kilnwarden").mkdir(parents=True)
            (config_dir / "kilnwarden" / "settings.json").write_text('{"port":8080}')
            (config_dir / "mymod").mkdir(parents=True)
            (config_dir / "mymod" / "prefs.json").write_text('{"x":1}')

            synced = config_sync.sync_config_directory(server_dir, config_dir, state_dir)
            self.assertIn("kiln/kiln.json", synced)
            self.assertIn("kiln/data/kilnwarden/settings.json", synced)
            self.assertIn("kiln/config/mymod/prefs.json", synced)
            self.assertFalse((server_dir / "kiln" / "config" / "enshrouded_server.json").exists())

            # Deleting mymod/prefs.json removes managed copy; kiln.json & worlds remain safe
            (config_dir / "mymod" / "prefs.json").unlink()
            (config_dir / "kiln.json").unlink()
            config_sync.sync_config_directory(server_dir, config_dir, state_dir)
            self.assertFalse((server_dir / "kiln" / "config" / "mymod" / "prefs.json").exists())
            self.assertTrue((server_dir / "kiln" / "kiln.json").exists())
            self.assertTrue((server_dir / "kiln" / "data" / "worlds" / "world.dat").exists())

            # Symlink in config_dir must be refused
            secret = root / "secret.txt"
            secret.write_text("nope")
            os.symlink(secret, config_dir / "evil-link.json")
            with self.assertRaises(ValueError):
                config_sync.sync_config_directory(server_dir, config_dir, state_dir)

    def test_write_kilnctl_instance_and_allow_unverified_policy(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(
                root,
                REQUIRE_NTSYNC="false",
                ALLOW_UNVERIFIED_GAME_BUILD="true",
                WINEDEBUG="-all,+timestamp",
                STOP_TIMEOUT="75",
            )
            wine_spec = root / "wine-spec"
            wine_spec.write_text("ge:GE-Proton11-11-x86_64\n")
            toml_path = config_sync.write_kilnctl_instance(
                query_port=15638,
                environ=env,
                wine_spec_file=wine_spec,
            )
            text = toml_path.read_text()
            self.assertIn('wine = "ge:GE-Proton11-11-x86_64"', text)
            self.assertIn("query_port = 15638", text)
            self.assertIn("require_ntsync = false", text)
            self.assertIn('policy = "any"', text)
            self.assertIn("policy_explicit = true", text)
            self.assertIn('WINEDEBUG = "-all,+timestamp"', text)


if __name__ == "__main__":
    unittest.main()

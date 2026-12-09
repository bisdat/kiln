# SPDX-License-Identifier: MIT
"""Tests for coordinated Kiln + SteamCMD updater and build-support gating."""

from __future__ import annotations

import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import helpers  # noqa: F401
from helpers import make_env_for_root, make_runtime_zip

from kiln_docker import updater


SAMPLE_APPINFO = """
\x1b[0mRedirecting stderr to '/tmp/stderr.txt'
"2278520"
{
\t"common"
\t{
\t\t"name"\t\t"Enshrouded Dedicated Server"
\t}
\t"depots"
\t{
\t\t"branches"
\t\t{
\t\t\t"public"
\t\t\t{
\t\t\t\t"buildid"\t\t"23456789"
\t\t\t\t"timeupdated"\t\t"1796800000"
\t\t\t}
\t\t\t"staging"
\t\t\t{
\t\t\t\t"buildid"\t\t"23459999"
\t\t\t}
\t\t}
\t}
}
"""


class UpdaterTests(unittest.TestCase):
    def test_parse_steam_appinfo_public_buildid(self) -> None:
        self.assertEqual(updater.parse_steam_appinfo_public_buildid(SAMPLE_APPINFO), "23456789")
        self.assertIsNone(updater.parse_steam_appinfo_public_buildid("no app info here"))
        self.assertIsNone(updater.parse_steam_appinfo_public_buildid('"2278520" { "depots" {} }'))

    def test_supported_builds_from_packs_index_respects_range_and_withdrawn(self) -> None:
        packs_index = {
            "format": 1,
            "packs": [
                {
                    "id": "good-pack",
                    "kiln": {"min": "0.2.0-dev.32.30", "max": "0.2.0-dev.32.99"},
                    "withdrawn": False,
                    "builds": [
                        {"side": "server", "steam_build": "23456789", "sha256": "a" * 64},
                        {"side": "client", "steam_build": "99999999", "sha256": "b" * 64},
                    ],
                },
                {
                    "id": "withdrawn-pack",
                    "kiln": {"min": "0.2.0-dev.32.30", "max": "0.2.0-dev.32.99"},
                    "withdrawn": True,
                    "builds": [{"side": "server", "steam_build": "88888888", "sha256": "c" * 64}],
                },
                {
                    "id": "old-pack",
                    "kiln": {"min": "0.2.0-dev.31.0", "max": "0.2.0-dev.31.99"},
                    "withdrawn": False,
                    "builds": [{"side": "server", "steam_build": "77777777", "sha256": "d" * 64}],
                },
            ],
        }
        builds = updater.supported_builds_from_packs_index(packs_index, "0.2.0-dev.32.33+beta.1")
        self.assertEqual(builds, {"23456789"})

    def test_evaluate_update_plan_decision_matrix(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(root)
            server_dir = root / "server"
            state_dir = root / "state"
            bundle = make_runtime_zip(root / "runtime.zip", "0.2.0-dev.32.33", ["11111111"])
            packs = {
                "format": 1,
                "packs": [
                    {
                        "id": "p1",
                        "kiln": {"min": "0.2.0-dev.32.30", "max": "0.2.0-dev.32.99"},
                        "withdrawn": False,
                        "builds": [{"side": "server", "steam_build": "22222222"}],
                    }
                ],
            }

            # 1. Fresh install proceeds even when remote build is unverified
            plan_fresh = updater.evaluate_update_plan(
                server_dir, state_dir, "33333333", "0.2.0-dev.32.33", "dev.32.33", bundle, packs, env
            )
            self.assertEqual(plan_fresh.game_update_action, "fresh_install")
            self.assertFalse(plan_fresh.game_build_supported)

            # Seed existing server build 11111111 + Kiln 0.2.0-dev.32.32
            (server_dir / "enshrouded_server.exe").write_bytes(b"MZ-old")
            (server_dir / "dinput8.dll").write_bytes(b"stub")
            (server_dir / "steamapps").mkdir(parents=True, exist_ok=True)
            (server_dir / "steamapps" / "appmanifest_2278520.acf").write_text('"buildid" "11111111"\n')
            (server_dir / "kiln").mkdir(parents=True, exist_ok=True)
            (server_dir / "kiln" / ".install.json").write_text(json.dumps({"runtime": {"version": "0.2.0-dev.32.32"}}))

            # 2. Same game build, newer Kiln -> Kiln-only update
            plan_kiln_only = updater.evaluate_update_plan(
                server_dir, state_dir, "11111111", "0.2.0-dev.32.33", "dev.32.33", bundle, packs, env
            )
            self.assertEqual(plan_kiln_only.game_update_action, "none")
            self.assertTrue(plan_kiln_only.kiln_needs_update)

            # 3. Supported new Steam build (in packs index) -> coordinated update
            plan_supported = updater.evaluate_update_plan(
                server_dir, state_dir, "22222222", "0.2.0-dev.32.33", "dev.32.33", bundle, packs, env
            )
            self.assertEqual(plan_supported.game_update_action, "update")
            self.assertTrue(plan_supported.game_build_supported)

            # 4. Unsupported new Steam build with hold=true -> held
            plan_held = updater.evaluate_update_plan(
                server_dir, state_dir, "99999999", "0.2.0-dev.32.33", "dev.32.33", bundle, packs, env
            )
            self.assertEqual(plan_held.game_update_action, "held")
            self.assertFalse(plan_held.game_build_supported)
            self.assertIn("HOLDING", plan_held.notes[0])
            self.assertIn("99999999", plan_held.notes[0])

            # 5. Unsupported new build with hold=false or ALLOW_UNVERIFIED_GAME_BUILD=true -> forced
            env_no_hold = {**env, "KILN_HOLD_UNSUPPORTED_GAME_UPDATE": "false"}
            plan_unheld = updater.evaluate_update_plan(
                server_dir, state_dir, "99999999", "0.2.0-dev.32.33", "dev.32.33", bundle, packs, env_no_hold
            )
            self.assertEqual(plan_unheld.game_update_action, "forced")

            env_override = {**env, "ALLOW_UNVERIFIED_GAME_BUILD": "true"}
            plan_forced = updater.evaluate_update_plan(
                server_dir, state_dir, "99999999", "0.2.0-dev.32.33", "dev.32.33", bundle, packs, env_override
            )
            self.assertEqual(plan_forced.game_update_action, "forced")

            # 6. Offline / missing remote build -> offline_skip
            plan_offline = updater.evaluate_update_plan(
                server_dir, state_dir, None, None, None, None, None, env
            )
            self.assertEqual(plan_offline.game_update_action, "offline_skip")

    def test_apply_coordinated_update_holds_game_and_deploys_kiln_only(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(root)
            server_dir = root / "server"
            state_dir = root / "state"
            (server_dir / "enshrouded_server.exe").write_bytes(b"MZ-111")
            (server_dir / "savegame").mkdir(parents=True, exist_ok=True)
            (server_dir / "savegame" / "world.dat").write_bytes(b"save")
            (server_dir / "dinput8.dll").write_bytes(b"old-dll")
            (server_dir / "steamapps").mkdir(parents=True, exist_ok=True)
            (server_dir / "steamapps" / "appmanifest_2278520.acf").write_text('"buildid" "11111111"\n')
            (server_dir / "kiln").mkdir(parents=True, exist_ok=True)
            (server_dir / "kiln" / ".install.json").write_text(json.dumps({"runtime": {"version": "0.2.0-dev.32.32"}}))

            bundle = make_runtime_zip(
                state_dir / "kiln" / "bundles" / "kiln-runtime-0.2.0-dev.32.33.zip",
                "0.2.0-dev.32.33",
                ["11111111"],
            )
            fake_kctl = state_dir / "kiln" / "bin" / "kilnctl"
            fake_kctl.parent.mkdir(parents=True, exist_ok=True)
            fake_kctl.write_text("#!/bin/sh\nexit 0\n")
            fake_kctl.chmod(0o755)

            events: list[str] = []

            def fake_deploy(**kwargs: object) -> None:
                events.append(f"deploy:{Path(str(kwargs['bundle_path'])).name}")

            def fake_steam_update(*_a: object, **_kw: object) -> None:
                events.append("steam_update")

            with mock.patch.object(updater, "resolve_target_kiln_release", return_value=("0.2.0-dev.32.33", "dev.32.33")), \
                 mock.patch.object(updater, "fetch_packs_index", return_value={"format": 1, "packs": []}), \
                 mock.patch.object(updater, "query_remote_steam_buildid", return_value="99999999"), \
                 mock.patch.object(updater, "run_steamcmd_app_update", side_effect=fake_steam_update), \
                 mock.patch.object(updater, "deploy_kiln_bundle", side_effect=fake_deploy), \
                 mock.patch.object(updater, "sync_build_packs", side_effect=lambda *_: events.append("build_packs")):
                plan = updater.apply_coordinated_update(
                    environ=env,
                    is_running_cb=lambda: True,
                    stop_server_cb=lambda: events.append("stop"),
                    start_server_cb=lambda: events.append("start"),
                )

            self.assertEqual(plan.game_update_action, "held")
            self.assertNotIn("steam_update", events)
            self.assertEqual(events, ["stop", f"deploy:{bundle.name}", "build_packs", "start"])
            # Pre-update backup ran before Kiln deploy
            manifests = list((root / "backups").glob("*.manifest.json"))
            self.assertEqual(len(manifests), 1)
            self.assertEqual(json.loads(manifests[0].read_text())["reason"], "pre-update")

    def test_apply_coordinated_update_supported_build_updates_cleanly(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(root)
            server_dir = root / "server"
            state_dir = root / "state"
            (server_dir / "enshrouded_server.exe").write_bytes(b"MZ-111")
            (server_dir / "savegame").mkdir(parents=True, exist_ok=True)
            (server_dir / "savegame" / "world.dat").write_bytes(b"save")
            (server_dir / "dinput8.dll").write_bytes(b"dll")
            (server_dir / "steamapps").mkdir(parents=True, exist_ok=True)
            (server_dir / "steamapps" / "appmanifest_2278520.acf").write_text('"buildid" "11111111"\n')
            (server_dir / "kiln").mkdir(parents=True, exist_ok=True)
            (server_dir / "kiln" / ".install.json").write_text(json.dumps({"runtime": {"version": "0.2.0-dev.32.33"}}))

            make_runtime_zip(
                state_dir / "kiln" / "bundles" / "kiln-runtime-0.2.0-dev.32.33.zip",
                "0.2.0-dev.32.33",
                ["11111111", "22222222"],
            )
            fake_kctl = state_dir / "kiln" / "bin" / "kilnctl"
            fake_kctl.parent.mkdir(parents=True, exist_ok=True)
            fake_kctl.write_text("#!/bin/sh\nexit 0\n")
            fake_kctl.chmod(0o755)

            events: list[str] = []

            def fake_steam_update(sdir: Path, *_a: object) -> None:
                events.append("steam_update")
                (sdir / "enshrouded_server.exe").write_bytes(b"MZ-222")
                (sdir / "steamapps" / "appmanifest_2278520.acf").write_text('"buildid" "22222222"\n')

            with mock.patch.object(updater, "resolve_target_kiln_release", return_value=("0.2.0-dev.32.33", "dev.32.33")), \
                 mock.patch.object(updater, "fetch_packs_index", return_value={"format": 1, "packs": []}), \
                 mock.patch.object(updater, "query_remote_steam_buildid", return_value="22222222"), \
                 mock.patch.object(updater, "run_steamcmd_app_update", side_effect=fake_steam_update), \
                 mock.patch.object(updater, "deploy_kiln_bundle", side_effect=lambda **_: events.append("deploy")), \
                 mock.patch.object(updater, "sync_build_packs", side_effect=lambda *_: events.append("build_packs")):
                plan = updater.apply_coordinated_update(
                    environ=env,
                    is_running_cb=lambda: False,
                    stop_server_cb=lambda: events.append("stop"),
                    start_server_cb=lambda: events.append("start"),
                )

            self.assertEqual(plan.game_update_action, "update")
            self.assertEqual(events, ["steam_update", "deploy", "build_packs"])
            state_doc = json.loads((state_dir / "update-state.json").read_text())
            self.assertEqual(state_doc["gameUpdateAction"], "update")


if __name__ == "__main__":
    unittest.main()

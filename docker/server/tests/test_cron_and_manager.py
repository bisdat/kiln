# SPDX-License-Identifier: MIT
"""Tests for CronSchedule and ServerManager lifecycle, signals, restarts, and control socket."""

from __future__ import annotations

import json
import subprocess
import tempfile
import threading
import time
import unittest
from datetime import datetime, timezone
from pathlib import Path

import helpers  # noqa: F401
from helpers import make_env_for_root

from kiln_docker import manager
from kiln_docker.cron import CronSchedule


class _FakePopenProc:
    def __init__(self, exit_after_rc: int | None = None):
        self.pid = 42424
        self._rc = exit_after_rc
        self._polled_once = False
        self.terminated = False
        self.killed = False

    def poll(self) -> int | None:
        if self._rc is not None:
            return self._rc
        return None

    def set_exit(self, rc: int) -> None:
        self._rc = rc

    def terminate(self) -> None:
        self.terminated = True
        self._rc = 0

    def kill(self) -> None:
        self.killed = True
        self._rc = -9

    def wait(self, timeout: float | None = None) -> int:
        _ = timeout
        return 0 if self._rc is None else self._rc


class CronAndManagerTests(unittest.TestCase):
    def test_cron_schedule_matching_and_errors(self) -> None:
        sched = CronSchedule.parse("0 */4 * * *")
        self.assertTrue(sched.matches(datetime(2026, 12, 9, 4, 0, tzinfo=timezone.utc)))
        self.assertFalse(sched.matches(datetime(2026, 12, 9, 5, 0, tzinfo=timezone.utc)))
        self.assertFalse(sched.matches(datetime(2026, 12, 9, 4, 1, tzinfo=timezone.utc)))

        weekday = CronSchedule.parse("30 5 * * 1-5")
        # 2026-12-09 is Wednesday (cron dow 3); 2026-12-13 is Sunday (cron dow 0, also 7 in parse)
        self.assertTrue(weekday.matches(datetime(2026, 12, 9, 5, 30, tzinfo=timezone.utc)))
        self.assertFalse(weekday.matches(datetime(2026, 12, 13, 5, 30, tzinfo=timezone.utc)))

        sunday = CronSchedule.parse("0 2 * * 7")
        self.assertTrue(sunday.matches(datetime(2026, 12, 13, 2, 0, tzinfo=timezone.utc)))
        self.assertTrue(CronSchedule.parse("@daily").matches(datetime(2026, 12, 9, 0, 0, tzinfo=timezone.utc)))

        with self.assertRaises(ValueError):
            CronSchedule.parse("bad expr")
        with self.assertRaises(ValueError):
            CronSchedule.parse("99 * * * *")

    def test_manager_lifecycle_socket_restart_75_and_sigterm_shutdown(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(
                root,
                UPDATE_ON_START="false",
                BACKUP_ON_STOP="true",
                BACKUP_ENABLED="true",
                BACKUP_CRON="off",
                BACKUP_COMPRESSION="gzip",
                REQUIRE_NTSYNC="false",
            )
            (root / "server" / "enshrouded_server.exe").write_bytes(b"MZ-stub")
            (root / "server" / "savegame").mkdir(parents=True, exist_ok=True)
            (root / "server" / "savegame" / "world.dat").write_bytes(b"save")

            launches: list[tuple[list[str], dict[str, str]]] = []
            procs: list[_FakePopenProc] = []
            stop_calls: list[list[str]] = []

            def fake_popen(cmd: list[str], env: dict[str, str] | None = None) -> _FakePopenProc:
                proc = _FakePopenProc()
                procs.append(proc)
                launches.append((cmd, dict(env or {})))
                return proc

            def fake_run(cmd: list[str], **_kw: object) -> subprocess.CompletedProcess[str]:
                if len(cmd) >= 2 and cmd[1] == "stop":
                    stop_calls.append(cmd)
                    if procs:
                        procs[-1].set_exit(0)
                return subprocess.CompletedProcess(cmd, 0, "", "")

            mgr = manager.ServerManager(
                environ=env,
                popen_fn=fake_popen,
                run_fn=fake_run,
                ensure_prefix_fn=lambda *_: None,
                preflight_fn=lambda *_: None,
                update_fn=lambda **_: None,
            )

            rc_box: list[int] = []

            def _runner() -> None:
                rc_box.append(mgr.run_forever())

            th = threading.Thread(target=_runner, daemon=True)
            th.start()

            # Wait for initial launch + control socket ready
            sock_path = root / "state" / "manager.sock"
            deadline = time.monotonic() + 5.0
            while (len(launches) < 1 or not sock_path.exists()) and time.monotonic() < deadline:
                time.sleep(0.05)
            self.assertEqual(len(launches), 1)
            self.assertIn("INVOCATION_ID", launches[0][1])

            # Query socket status & manual backup
            status_resp = manager.send_socket_command({"cmd": "status"}, environ=env)
            self.assertEqual(status_resp, {"ok": True, "running": True, "pid": 42424, "instance": "enshrouded"})

            bk_resp = manager.send_socket_command({"cmd": "backup", "reason": "manual"}, environ=env)
            self.assertIsNotNone(bk_resp)
            assert bk_resp is not None
            self.assertTrue(bk_resp["ok"])

            # Simulate Kilnwarden restart (exit 75) -> supervisor relaunches cleanly
            procs[0].set_exit(75)
            deadline = time.monotonic() + 5.0
            while len(launches) < 2 and time.monotonic() < deadline:
                time.sleep(0.05)
            self.assertEqual(len(launches), 2)

            # Request graceful shutdown -> calls kilnctl stop and creates shutdown backup
            mgr.request_stop()
            th.join(timeout=5.0)
            self.assertFalse(th.is_alive())
            self.assertEqual(rc_box, [0])
            self.assertEqual(len(stop_calls), 1)

            reasons = sorted(
                json.loads(p.read_text())["reason"] for p in (root / "backups").glob("*.manifest.json")
            )
            self.assertEqual(reasons, ["manual", "shutdown"])

    def test_manager_halts_on_refusal_exit_code_2(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            env = make_env_for_root(
                root,
                UPDATE_ON_START="false",
                BACKUP_ON_STOP="false",
                BACKUP_CRON="off",
                REQUIRE_NTSYNC="false",
            )
            (root / "server" / "enshrouded_server.exe").write_bytes(b"MZ-stub")
            launch_count = 0

            def fake_popen(cmd: list[str], env: dict[str, str] | None = None) -> _FakePopenProc:
                nonlocal launch_count
                _ = cmd, env
                launch_count += 1
                return _FakePopenProc(exit_after_rc=2)

            mgr = manager.ServerManager(
                environ=env,
                popen_fn=fake_popen,
                run_fn=lambda cmd, **_: subprocess.CompletedProcess(cmd, 0, "", ""),
                ensure_prefix_fn=lambda *_: None,
                preflight_fn=lambda *_: None,
                enable_socket=False,
            )
            rc = mgr.run_forever()
            self.assertEqual(rc, 2)
            self.assertEqual(launch_count, 1)


if __name__ == "__main__":
    unittest.main()

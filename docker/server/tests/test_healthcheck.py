# SPDX-License-Identifier: MIT
"""Tests for healthcheck maintenance lock, kilnctl status check, and UDP A2S_INFO query."""

from __future__ import annotations

import json
import os
import socket
import subprocess
import tempfile
import threading
import unittest
from pathlib import Path

import helpers  # noqa: F401
from helpers import make_env_for_root

from kiln_docker import healthcheck


class _MockA2SServer(threading.Thread):
    def __init__(self, challenge: bytes = b"\x11\x22\x33\x44", server_name: str = "Kiln Test Server"):
        super().__init__(daemon=True)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        self.challenge = challenge
        self.server_name = server_name
        self._stop = False

    def run(self) -> None:
        self.sock.settimeout(0.2)
        while not self._stop:
            try:
                data, addr = self.sock.recvfrom(4096)
            except socket.timeout:
                continue
            except OSError:
                break
            if data == healthcheck.A2S_INFO_PAYLOAD:
                self.sock.sendto(b"\xff\xff\xff\xffA" + self.challenge, addr)
            elif data == healthcheck.A2S_INFO_PAYLOAD + self.challenge:
                payload = b"\xff\xff\xff\xffI\x11" + self.server_name.encode("utf-8") + b"\x00Enshrouded\x00"
                self.sock.sendto(payload, addr)

    def stop(self) -> None:
        self._stop = True
        self.sock.close()


class HealthcheckTests(unittest.TestCase):
    def test_a2s_info_challenge_response_and_check_health(self) -> None:
        srv = _MockA2SServer()
        srv.start()
        try:
            with tempfile.TemporaryDirectory() as td:
                root = Path(td)
                env = make_env_for_root(root, QUERY_PORT=str(srv.port))
                (root / "server" / "enshrouded_server.json").write_text(
                    json.dumps({"name": "S", "queryPort": srv.port})
                )

                ok, info = healthcheck.check_health(
                    environ=env,
                    runner=lambda cmd, **_: subprocess.CompletedProcess(cmd, 0, "running\n", ""),
                )
                self.assertTrue(ok, info)
                self.assertIn("Kiln Test Server", info)

                # Dead kilnctl status fails even if socket answers
                ok_dead, detail = healthcheck.check_health(
                    environ=env,
                    runner=lambda cmd, **_: subprocess.CompletedProcess(cmd, 3, "", "stopped"),
                )
                self.assertFalse(ok_dead)
                self.assertIn("exited 3", detail)

                # Active maintenance lock with current live PID bypasses health failure while updating
                (root / "state" / "maintenance.lock").write_text(
                    json.dumps({"reason": "update", "pid": os.getpid()})
                )
                ok_maint, msg = healthcheck.check_health(
                    environ=env,
                    runner=lambda cmd, **_: subprocess.CompletedProcess(cmd, 3, "", "stopped"),
                )
                self.assertTrue(ok_maint)
                self.assertIn("maintenance active", msg)

                # Stale dead-PID maintenance lock is ignored
                (root / "state" / "maintenance.lock").write_text(
                    json.dumps({"reason": "update", "pid": 9999999})
                )
                ok_stale, _ = healthcheck.check_health(
                    environ=env,
                    runner=lambda cmd, **_: subprocess.CompletedProcess(cmd, 3, "", "stopped"),
                )
                self.assertFalse(ok_stale)
        finally:
            srv.stop()


if __name__ == "__main__":
    unittest.main()

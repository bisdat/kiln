#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""tools/deploy-server.sh and the private .NET runtime (.cache/dotnet-win-x64, tools/package/fetch-dotnet.sh).

A fresh worktree has no .cache, and the deploy used to stop at its last step with rsync rc 23 (after the whole build).
The script now checks the runtime first and fetches it when it is missing. Each case copies deploy-server.sh next to a
stub fetch-dotnet.sh (the real one downloads) in a scratch tree, and ends the deploy at the ShroudForge completeness
check, the first step after the fetch, so nothing is built and no server folder is written:
    python3 -I tools/release/test_deploy_dotnet.py
"""
import os
import shutil
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

# Stands in for fetch-dotnet.sh: logs its arguments; "--check" succeeds when STUB_CACHED is 1; a plain run makes the
# cache (or fails when STUB_FETCH_FAILS is 1, as an offline machine's curl would).
FETCH_STUB = """#!/bin/sh
echo "$*" >> "$STUB_LOG"
if [ "$1" = "--check" ]; then [ "$STUB_CACHED" = 1 ]; exit; fi
if [ "$STUB_FETCH_FAILS" = 1 ]; then echo "fetch-dotnet: curl: (6) Could not resolve host" >&2; exit 6; fi
mkdir -p "$(dirname "$0")/../../.cache/dotnet-win-x64/root"
"""


def put(path, text, executable=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    if executable:
        path.chmod(path.stat().st_mode | stat.S_IXUSR)


class DeployDotnetTests(unittest.TestCase):
    def deploy(self, *, cached, fetch_fails=False, args=("--no-build",)):
        tmp = tempfile.TemporaryDirectory(prefix="kiln-deploy-dotnet-")
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        script = root / "repo/tools/deploy-server.sh"
        script.parent.mkdir(parents=True)
        shutil.copyfile(REPO / "tools/deploy-server.sh", script)
        put(root / "repo/tools/package/fetch-dotnet.sh", FETCH_STUB, True)
        server, out, log = root / "server", root / "build", root / "fetch.log"
        put(server / "enshrouded_server.exe", "fixture only - never executed")
        # an incomplete ShroudForge component: the deploy ends there, right after the .NET step
        put(out / "shroudforge-build/shroudforge/version.json", "{}")
        env = dict(os.environ, KILN_OUT=str(out), STUB_LOG=str(log), STUB_CACHED="1" if cached else "0",
                   STUB_FETCH_FAILS="1" if fetch_fails else "0")
        done = subprocess.run(["bash", str(script), str(server), *args], env=env, capture_output=True, text=True)
        calls = log.read_text().splitlines() if log.exists() else []
        return done, calls, server

    def test_a_missing_runtime_is_fetched_first_with_a_message(self):
        done, calls, server = self.deploy(cached=False)
        self.assertEqual(calls, ["--check", ""], done.stderr)
        self.assertIn("fetching it with tools/package/fetch-dotnet.sh", done.stderr)
        self.assertIn("a fresh worktree has none", done.stderr)
        # it went on past the fetch: the one failure left is the fixture's incomplete ShroudForge component
        self.assertIn("incomplete ShroudForge component", done.stderr)
        self.assertNotEqual(done.returncode, 0)
        self.assertFalse((server / "kiln").exists())

    def test_the_fetch_comes_before_the_build(self):
        # without --no-build the build would run first in the old order; here it must not be reached when the fetch fails
        done, calls, server = self.deploy(cached=False, fetch_fails=True, args=())
        self.assertEqual(calls, ["--check", ""], done.stderr)
        self.assertNotEqual(done.returncode, 0)
        self.assertIn("tools/package/fetch-dotnet.sh failed", done.stderr)
        self.assertIn("cannot be laid out without the pinned .NET runtime", done.stderr)
        self.assertNotIn("incomplete ShroudForge", done.stderr)
        self.assertFalse((server / "kiln").exists())

    def test_a_cached_runtime_is_only_checked(self):
        done, calls, _ = self.deploy(cached=True)
        self.assertEqual(calls, ["--check"], done.stderr)
        self.assertNotIn("fetching", done.stderr)
        self.assertIn("incomplete ShroudForge component", done.stderr)

    def test_the_real_check_is_quiet_and_idempotent_on_a_good_cache(self):
        real = REPO / ".cache/dotnet-win-x64"
        if not (real / "runtime.zip").is_file():
            self.skipTest("no .cache/dotnet-win-x64 in this checkout")
        for _ in range(2):  # twice: nothing is downloaded or unpacked, the same answer
            done = subprocess.run([str(REPO / "tools/package/fetch-dotnet.sh"), "--check"], capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)


if __name__ == "__main__":
    unittest.main()

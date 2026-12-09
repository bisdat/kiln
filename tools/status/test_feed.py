import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from contextlib import redirect_stdout, redirect_stderr

_REPO_ROOT = str(Path(__file__).resolve().parents[2])
if _REPO_ROOT not in sys.path:
    sys.path.insert(0, _REPO_ROOT)

from tools.status import feed


class FeedCliTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.feed_path = Path(self.tmp.name) / "status" / "feed.json"

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def run_cli(self, *args: str) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = feed.main(list(args))
        return code, out.getvalue(), err.getvalue()

    def read_doc(self) -> dict:
        return json.loads(self.feed_path.read_text(encoding="utf-8"))

    def test_set_release_and_packs_preserve_untouched_sections(self) -> None:
        code, _, err = self.run_cli(
            "announce",
            "add",
            str(self.feed_path),
            "--id",
            "patch-day",
            "--severity",
            "warning",
            "--title",
            "Game patched today",
            "--body",
            "Waiting for updated pack.",
            "--action-label",
            "Read notes",
            "--action-url",
            "https://frostdev.io/kiln",
            "--channels",
            "dev",
            "beta",
            "--distributions",
            "direct,nexus",
            "--starts-at",
            "2026-12-09T16:00:00Z",
            "--expires-at",
            "2026-12-10T16:00:00Z",
            "--non-dismissible",
            "--notify",
        )
        self.assertEqual(code, 0, err)

        code, _, err = self.run_cli(
            "set-release",
            str(self.feed_path),
            "--channel",
            "dev",
            "--version",
            "0.2.0-dev.32.33",
            "--published-at",
            "2026-12-09T17:00:00Z",
            "--summary",
            "Live status dock",
            "--notes-url",
            "https://github.com/frostdev-ops/kiln/releases/tag/v0.2.0-dev.32.33",
        )
        self.assertEqual(code, 0, err)

        sha = "ab" * 32
        code, _, err = self.run_cli(
            "set-packs",
            str(self.feed_path),
            "--updated-at",
            "2026-12-09T17:05:00Z",
            "--index-sha256",
            sha.upper(),
            "--latest-build",
            "18824011",
        )
        self.assertEqual(code, 0, err)

        doc = self.read_doc()
        self.assertEqual(doc["format"], 1)
        self.assertEqual(doc["pollSeconds"], {"min": 60, "max": 180})
        self.assertEqual(doc["latest"]["dev"]["version"], "0.2.0-dev.32.33")
        self.assertIsNone(doc["latest"]["stable"])
        self.assertEqual(doc["packs"]["indexSha256"], sha)
        self.assertEqual(doc["packs"]["latestBuild"], "18824011")
        self.assertEqual(len(doc["announcements"]), 1)
        ann = doc["announcements"][0]
        self.assertEqual(ann["id"], "patch-day")
        self.assertEqual(ann["channels"], ["dev", "beta"])
        self.assertEqual(ann["distributions"], ["direct", "nexus"])
        self.assertFalse(ann["dismissible"])
        self.assertTrue(ann["notify"])

        # Validate succeeds and file mode allows nginx read (0o644).
        code, out, err = self.run_cli("validate", str(self.feed_path))
        self.assertEqual(code, 0, err)
        self.assertIn("OK:", out)
        self.assertEqual(self.feed_path.stat().st_mode & 0o777, 0o644)

    def test_announce_upsert_list_remove_and_clear(self) -> None:
        self.run_cli(
            "announce",
            "add",
            str(self.feed_path),
            "--id",
            "a1",
            "--severity",
            "info",
            "--title",
            "First title",
        )
        self.run_cli(
            "announce",
            "add",
            str(self.feed_path),
            "--id",
            "a1",
            "--severity",
            "critical",
            "--title",
            "Updated title",
        )
        doc = self.read_doc()
        self.assertEqual(len(doc["announcements"]), 1)
        self.assertEqual(doc["announcements"][0]["title"], "Updated title")

        code, out, _ = self.run_cli("announce", "list", str(self.feed_path))
        self.assertEqual(code, 0)
        self.assertIn("a1\tcritical", out)

        self.run_cli("announce", "add", str(self.feed_path), "--id", "a2", "--severity", "info", "--title", "Second")
        code, _, _ = self.run_cli("announce", "remove", str(self.feed_path), "--id", "a1")
        self.assertEqual(code, 0)
        self.assertEqual([a["id"] for a in self.read_doc()["announcements"]], ["a2"])

        code, _, _ = self.run_cli("announce", "clear", str(self.feed_path))
        self.assertEqual(code, 0)
        self.assertEqual(self.read_doc()["announcements"], [])

    def test_rejects_unsafe_urls_bad_dates_and_bad_sha(self) -> None:
        code, _, err = self.run_cli(
            "announce",
            "add",
            str(self.feed_path),
            "--id",
            "bad-url",
            "--severity",
            "info",
            "--title",
            "Bad",
            "--action-label",
            "Open",
            "--action-url",
            "http://frostdev.io/insecure",
        )
        self.assertNotEqual(code, 0)
        self.assertIn("https://", err)

        code, _, _ = self.run_cli(
            "set-packs",
            str(self.feed_path),
            "--updated-at",
            "not-a-timestamp",
        )
        self.assertNotEqual(code, 0)

        code, _, _ = self.run_cli(
            "set-packs",
            str(self.feed_path),
            "--updated-at",
            "2026-12-09T12:00:00Z",
            "--index-sha256",
            "short-hex",
        )
        self.assertNotEqual(code, 0)

        # Reject action-label without action-url, invalid IDs, and inverted time windows.
        code, _, _ = self.run_cli(
            "announce",
            "add",
            str(self.feed_path),
            "--id",
            "missing-url",
            "--severity",
            "info",
            "--title",
            "Test",
            "--action-label",
            "Click",
        )
        self.assertNotEqual(code, 0)

        code, _, _ = self.run_cli(
            "announce",
            "add",
            str(self.feed_path),
            "--id",
            "bad-window",
            "--severity",
            "info",
            "--title",
            "Test",
            "--starts-at",
            "2026-12-10T12:00:00Z",
            "--expires-at",
            "2026-12-09T12:00:00Z",
        )
        self.assertNotEqual(code, 0)

    def test_null_sections_and_leading_hyphen_summary_work(self) -> None:
        self.feed_path.parent.mkdir(parents=True, exist_ok=True)
        self.feed_path.write_text(
            json.dumps({
                "format": 1,
                "updatedAt": "2026-12-09T12:00:00Z",
                "pollSeconds": None,
                "latest": None,
                "packs": None,
                "announcements": None,
            }),
            encoding="utf-8",
        )
        code, _, err = self.run_cli(
            "set-release",
            str(self.feed_path),
            "--channel",
            "dev",
            "--version",
            "0.2.0-dev.32.40",
            "--summary=- Fix 'quoted' \"summary\" $vars",
        )
        self.assertEqual(code, 0, err)
        doc = self.read_doc()
        self.assertEqual(doc["latest"]["dev"]["summary"], "- Fix 'quoted' \"summary\" $vars")
        self.assertEqual(doc["announcements"], [])
        self.assertEqual(doc["pollSeconds"], {"min": 60, "max": 180})


if __name__ == "__main__":
    unittest.main()

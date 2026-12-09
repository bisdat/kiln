# SPDX-License-Identifier: MIT
"""Read-only exact-build check of kiln.content's hooks on the game's shown-item swap (content.shown_self, _tooltip,
_presentation; shown_self.h; docs/re/building.md "In an inventory"). Never executes a game binary.

For each client exe given, the three sigdb patterns (sigdb/symbols/client.d/content.json) match exactly once, and the code
around each hook site is what the handlers assume:
  - content/ItemShown: the helper reads ItemInfo.flags and, for IsBlueprint (test al,8), loads a tool id with mov ebx,imm32;
    it writes {ebx, name, description} and present 1 at out+0xc, or present 0 on the no-tool path; its callers test the byte
    at their out+0xc (present) before they take the answer's id or name;
  - content/ItemShownTooltip / content/ItemShownPresentation: each IsBlueprint branch above the site looks the tool up with
    mov ecx,imm32; call ItemRegistryFind and keeps the result in the register the site then tests (rsi / rdi), while the
    item stays in r14 / rsi; the tool id the IsBlueprint branches load is the helper's.

    KILN_SHOWN_CLIENT_EXES=<26430625.exe>:<27054636.exe>:<27063612.exe>:<27093864.exe> \\
        python3 -I native/services/content/tests/shown_self_sigdb_test.py
"""
import json
import os
from pathlib import Path
import re
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools/sigport"))
from peimg import Image  # noqa: E402
from defs import Tree  # noqa: E402
from sigdb_check import Resolver  # noqa: E402
sys.path.insert(0, str(ROOT / "tools/sigport/tests"))
from test_items_shownas import PATTERN as TABLE_PATTERN, managed_table  # noqa: E402

CALLERS = {
    "5d9ef2f1": [0xbfaa77, 0xc10287, 0xc235c4, 0xd1a85c],
    "9dc2f50d": [0xc05517, 0xc1bc76, 0xc304f4, 0xd32658],
    "20f1d447": [0xc054b7, 0xc1bc06, 0xc30484, 0xd32508],
    "12360f80": [0xc05a47, 0xc1c196, 0xc30a84, 0xd32b58],
    "598f0973": [0xc05cc7, 0xc1c416, 0xc30d04, 0xd32dd8],
}

DEFS = ROOT / "sigdb/symbols/client.d/content.json"
FIND = "content/ItemRegistryFind"
KNOWN = {  # sha256 prefix -> (helper, tooltip site, presentation site), the addresses the docs name
    "5d9ef2f1": (0xd3e130, 0xb212d1, 0xb1a5a6),  # client 26430625
    "9dc2f50d": (0xd56800, 0xb275d1, 0xb209a6),  # client 27054636
    "20f1d447": (0xd566b0, 0xb275a1, 0xb20976),  # client 27063612
    "12360f80": (0xd56d40, 0xb27af1, 0xb20ec6),  # client 27093864
    "598f0973": (0xd56fc0, 0xb27d61, 0xb21136),  # client 27234833
}


def pattern(name):
    doc = json.loads(DEFS.read_text())
    return doc["symbols"][name]["find"][0]["pattern"]


def exes():
    raw = os.environ.get("KILN_SHOWN_CLIENT_EXES", "")
    return [p for p in raw.split(":") if p]


def item_find(image):
    """content/ItemRegistryFind (server.d/content.json's pattern, which the client shares): the lookup the branches call."""
    d = json.loads((ROOT / "sigdb/symbols/server.d/content.json").read_text())
    p = re.sub(r"\{[^}]+:d8\}", "??", d["symbols"][FIND]["find"][0]["pattern"])
    hits = image.find(p, limit=3)
    return hits[0] if len(hits) == 1 else None


def calls_to(image, target, lo, hi):
    """rel32 call sites in [lo, hi) whose target is `target`."""
    b = image.img
    out = []
    for p in range(lo, hi - 4):
        if b[p] == 0xE8 and p + 5 + struct.unpack_from("<i", b, p + 1)[0] == target:
            out.append(p)
    return out


class ShownSelf(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.paths = exes()
        if not cls.paths:
            raise unittest.SkipTest("set KILN_SHOWN_CLIENT_EXES to read-only copies of the client exes (':'-separated)")

    def each(self):
        import hashlib
        for path in self.paths:
            raw = Path(path).read_bytes()
            sha = hashlib.sha256(raw).hexdigest()
            yield sha[:8], Image(path)

    def test_patterns_match_once_where_the_docs_say(self):
        for sha, image in self.each():
            got = []
            for name in ("content/ItemShown", "content/ItemShownTooltip", "content/ItemShownPresentation"):
                hits = image.find(pattern(name), limit=5)
                self.assertEqual(len(hits), 1, f"{sha} {name}: {[hex(h) for h in hits]}")
                got.append(hits[0])
            print(f"client {sha}: helper {got[0]:#x}, tooltip site {got[1]:#x}, presentation site {got[2]:#x}", flush=True)
            if sha in KNOWN:
                self.assertEqual(tuple(got), KNOWN[sha], sha)

    def test_helper_answer_and_callers_read_present(self):
        for sha, image in self.each():
            b = image.img
            h = image.find(pattern("content/ItemShown"), limit=2)[0]
            # the IsBlueprint tool id: test al,8 ; je +7 ; mov ebx, imm32
            at = h + 0x16
            self.assertEqual(b[at:at + 2], b"\x8b\x82", sha)
            self.assertEqual(b[at + 6:at + 10], b"\xa8\x08\x74\x07", sha)
            self.assertEqual(b[at + 10], 0xBB, sha)
            tool = struct.unpack_from("<I", b, at + 11)[0]
            body = b[h:h + 0x120]
            # mov [rsi],ebx ; ... mov byte [rsi+0xc],1  and the no-tool path: mov byte [rcx+0xc],0
            self.assertIn(b"\x89\x1e", body, sha)
            self.assertIn(b"\xc6\x46\x0c\x01", body, sha)
            self.assertIn(b"\xc6\x41\x0c\x00", body, sha)
            callers = calls_to(image, h, image.text_va, image.text_va + len(image.text))
            self.assertGreaterEqual(len(callers), 4, sha)
            if sha in CALLERS:
                self.assertEqual(callers, CALLERS[sha], "review every helper caller, not just a sample")
            for c in callers:
                # the caller passes out = lea rcx,[rsp+d8] (48 8D 4C 24 d8) or [rbp+d8] (48 8D 4D d8) and, as its next
                # instruction, compares the answer's present byte, out+0xc (a cmp: REX 38 /r or 80 /7)
                before = b[c - 8:c]
                m = re.search(rb"\x48\x8d(?:\x4c\x24|\x4d)(.)", before, re.S)
                self.assertIsNotNone(m, f"{sha} caller {c:#x}: no lea rcx, [rsp/rbp+d8] before the call: {before.hex()}")
                present = (m.group(1)[0] + 0xC) & 0xFF
                after = b[c + 5:c + 13]
                self.assertTrue(after[0] in (0x40, 0x44, 0x80) and (after[1] in (0x38, 0x7C) or after[0] == 0x80),
                                f"{sha} caller {c:#x}: no cmp right after the call: {after.hex()}")
                self.assertIn(present, after[2:6], f"{sha} caller {c:#x}: the cmp is not on out+0xc: {after.hex()}")
            print(f"client {sha}: IsBlueprint -> {tool:#x}; {len(callers)} callers read present", flush=True)

    def test_managed_table_matches_all_five_native_branches_on_each_build(self):
        for sha, image in self.each():
            hits = image.find(TABLE_PATTERN, limit=3)
            h = image.find(pattern("content/ItemShown"), limit=2)[0]
            self.assertEqual(hits, [h + 0x16], sha)
            b, at = image.img, hits[0]
            rows = []
            for k in range(4):
                row = at + 6 + 11 * k
                rows.append((b[row + 1], struct.unpack_from("<I", b, row + 5)[0]))
            last = at + 6 + 11 * 4
            rows.append((1 << b[last + 3], struct.unpack_from("<I", b, last + 11)[0]))
            self.assertEqual(rows, managed_table(), sha)
            print(f"client {sha}: all five native shown-item branches match the managed table", flush=True)

    def test_answer_layout_is_captured_from_each_build(self):
        tree = Tree(ROOT / "sigdb/symbols/client.json")
        names = {"content/ItemShown", "@content/ItemShown.layout"}
        constants = {"content/shown.name": 4, "content/shown.description": 8, "content/shown.present": 12}
        doc = {
            "symbols": {n: tree.doc["symbols"][n] for n in names},
            "constants": {n: tree.doc["constants"][n] for n in constants},
            "features": {"content.shown_self": tree.doc["features"]["content.shown_self"]},
        }
        for sha, image in self.each():
            symbols, values, features = Resolver(image, doc).run()
            self.assertTrue(features["content.shown_self"], (sha, symbols, values))
            for name, expected in constants.items():
                self.assertEqual(values[name]["value"], expected, (sha, name, values[name]))
            print(f"client {sha}: answer layout captures name +4, description +8, present +12", flush=True)

    def _branch(self, image, site, keep):
        """The IsBlueprint branch above a site: mov ecx, imm32 ; call ItemRegistryFind ; ... mov <keep>, rax, within 0x200."""
        find = item_find(image)
        self.assertIsNotNone(find, "content/ItemRegistryFind resolves")
        b = image.img
        sites = calls_to(image, find, site - 0x200, site)
        loads = []
        for c in sites:
            if b[c - 5] == 0xB9:  # mov ecx, imm32 right before the call
                tail = b[c + 5:c + 0x20]
                self.assertIn(keep, tail, f"call {c:#x}: the result goes to the register the site tests")
                loads.append(struct.unpack_from("<I", b, c - 4)[0])
        return loads

    def test_inline_sites_keep_the_tool_lookup_in_the_tested_register(self):
        for sha, image in self.each():
            b = image.img
            h = image.find(pattern("content/ItemShown"), limit=2)[0]
            tool = struct.unpack_from("<I", b, h + 0x16 + 11)[0]
            tip = image.find(pattern("content/ItemShownTooltip"), limit=2)[0]
            pres = image.find(pattern("content/ItemShownPresentation"), limit=2)[0]
            tip_ids = self._branch(image, tip, b"\x48\x8b\xf0")     # mov rsi, rax
            pres_ids = self._branch(image, pres, b"\x48\x8b\xf8")   # mov rdi, rax
            self.assertIn(tool, tip_ids, f"{sha}: the tooltip's IsBlueprint branch looks the helper's tool up")
            self.assertIn(tool, pres_ids, f"{sha}: the presentation's IsBlueprint branch looks the helper's tool up")
            print(f"client {sha}: tooltip branches look up {[hex(i) for i in tip_ids]}, presentation {[hex(i) for i in pres_ids]}",
                  flush=True)


if __name__ == "__main__":
    unittest.main()

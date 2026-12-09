# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for kiln.client.build_cursor (sigdb feature client.build_cursor_query,
sigdb/symbols/client.d/client-build-cursor.json, docs/re/client.md "The building cursor's query"); these tests never
execute a game binary.

The game's client_cursor program calls, right after the gameplay crosshair trace, its cursor query with rcx = a result in
its own frame: an optional hit {32.32 position at +0, surface normal at +client/cursorq.normal, hovered material,
set byte at +client/cursorq.valid}. The building cursor's transforms (and so the ghost and the cursor input the server
judges again) are made of it. Kiln's link is the instruction right after the query's call: it writes a session's target
over the result there. The exe's sha256 picks the build's reviewed places (BUILDS); run once per client exe:

    KILN_BUILD_CURSOR_CLIENT_EXE=<read-only copy of enshrouded.exe 26430625..27234833> \\
        python3 -I tools/sigport/tests/test_client_build_cursor.py
"""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from peimg import Image
from sides import merged
from sigdb_check import Resolver, parse

ROOT = Path(__file__).resolve().parents[3]
ENV = "KILN_BUILD_CURSOR_CLIENT_EXE"
FRAGMENT = ROOT / "sigdb/symbols/client.d/client-build-cursor.json"
SERVICE = ROOT / "native/core/src/services/client_build_cursor_service.cpp"
FEATURE = "client.build_cursor_query"
# Per client build: the link (the instruction after the query's call), the query, the result in client_cursor's frame
# and the crosshair link before it (client/CrosshairObserved: the same program, the call before).
BUILDS = {
    "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77": dict(  # client 26430625
        site=0x29562B, query=0x2905C0, result=0x350, crosshair=0x29560D),
    "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c": dict(  # client 27054636
        site=0x297DA6, query=0x292A60, result=0x390, crosshair=0x297D88),
    "20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d": dict(  # client 27063612
        site=0x297DA6, query=0x292A60, result=0x390, crosshair=0x297D88),
    "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33": dict(  # client 27093864
        site=0x297ED6, query=0x292B90, result=0x390, crosshair=0x297EB8),
    "598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6": dict(  # client 27234833
        site=0x297FC6, query=0x292C80, result=0x390, crosshair=0x297FA8),
}
# the result's fields, the same on every reviewed client
VALID, NORMAL, MATERIAL = 0x28, 0x18, 0x24


class BuildCursorDefinitions(unittest.TestCase):
    """What needs no exe: the fragment's shape and the service's exact scope."""

    def test_the_feature_names_every_symbol_and_constant_of_the_fragment(self):
        doc = json.loads(FRAGMENT.read_text())
        self.assertEqual("client", doc["side"])
        feature = doc["features"][FEATURE]
        self.assertEqual(sorted([*doc["symbols"], "client/CursorQuery"]), sorted(feature["symbols"]))
        self.assertEqual(sorted(doc["constants"]), sorted(feature["constants"]))
        for name in feature["constants"]:  # all captured per build, none fixed
            self.assertNotIn("value", doc["constants"][name], name)

    def test_the_service_reads_exactly_the_features_constants_and_its_one_site(self):
        # S5: a capture is an input only of the feature whose code reads it, and nothing reads a capture it does not need
        code = SERVICE.read_text()
        feature = json.loads(FRAGMENT.read_text())["features"][FEATURE]
        self.assertEqual(sorted(feature["constants"]), sorted(set(re.findall(r'sigdb::constant\("([^"]+)"', code))))
        self.assertEqual(["client/CursorQueryObserved"], re.findall(r'sigdb::symbol\("([^"]+)"', code))
        self.assertIn(f'kFeature = "{FEATURE}"', code)
        # no other Kiln source reads a client/cursorq capture
        users = sorted(str(p.relative_to(ROOT)) for p in (ROOT / "native").rglob("*.[ch]pp")
                       if 'constant("client/cursorq.' in p.read_text(errors="replace"))
        self.assertEqual(["native/core/src/services/client_build_cursor_service.cpp"], users)

    def test_the_server_composition_has_no_build_cursor(self):
        doc = merged(ROOT / "sigdb/symbols/server.json")
        self.assertNotIn(FEATURE, doc.get("features", {}))


class BuildCursorSignatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        exe = os.environ.get(ENV)
        if not exe:
            raise unittest.SkipTest(f"set {ENV} to a read-only copy of a reviewed enshrouded.exe")
        cls.exe = Path(exe)
        cls.sha = hashlib.sha256(cls.exe.read_bytes()).hexdigest()
        if cls.sha not in BUILDS:
            raise unittest.SkipTest(f"{exe} is no client build these checks were reviewed on")
        cls.b = BUILDS[cls.sha]
        cls.image = Image(cls.exe)
        cls.resolver = Resolver(cls.image, merged(ROOT / "sigdb/symbols/client.json"))
        cls.syms, cls.consts, cls.features = cls.resolver.run()

    def disasm(self, lo, hi):
        import capstone
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        return list(md.disasm(bytes(self.image.img[lo:hi]), lo))

    def test_the_feature_resolves_at_the_reviewed_places(self):
        self.assertTrue(self.features.get(FEATURE))
        self.assertEqual(self.b["site"], self.syms["client/CursorQueryObserved"]["rva"])
        self.assertEqual(self.b["query"], self.syms["client/CursorQuery"]["rva"])
        result = self.b["result"]
        want = {"client/cursorq.result": result, "client/cursorq.valid": VALID, "client/cursorq.normal": NORMAL,
                "client/cursorq.valid_at": result + VALID, "client/cursorq.material_at": result + MATERIAL}
        self.assertEqual(want, {k: self.consts[k]["value"] for k in want})

    def test_every_symbol_has_one_strategy_that_matches_once_in_its_scope(self):
        doc = json.loads(FRAGMENT.read_text())
        for name, definition in doc["symbols"].items():
            counts = []
            for strategy in definition["find"]:
                lo, hi = self.resolver.text_lo, self.resolver.text_hi
                if "scope" in strategy:
                    lo = self.syms[strategy["scope"]["symbol"]]["rva"]
                    hi = min(hi, lo + strategy["scope"]["size"])
                counts.append(len(self.resolver.scan(parse(strategy["pattern"])[0], lo, hi)))
            if name.startswith("@"):
                self.assertEqual([1] * len(counts), counts, name)
            else:
                self.assertEqual(1, counts.count(1), name)
                self.assertEqual(len(counts) - 1, counts.count(0), name)

    def test_the_link_follows_the_query_call_with_a_relocatable_instruction(self):
        img = self.image.img
        site, query, result = self.b["site"], self.b["query"], self.b["result"]
        call = site - 5
        self.assertEqual(0xE8, img[call])
        self.assertEqual(query, call + 5 + struct.unpack_from("<i", img, call + 1)[0])
        # rcx = the result in the frame: lea rcx, [rbp + result]
        self.assertEqual(bytes.fromhex("48 8d 8d") + struct.pack("<I", result), bytes(img[call - 7:call]))
        # the link's instruction: mov rcx, [rbp + disp32], 7 bytes, no rip-relative operand, no branch
        ins = self.disasm(site, site + 16)[0]
        self.assertEqual(("mov", 7), (ins.mnemonic, ins.size))
        self.assertTrue(ins.op_str.startswith("rcx, qword ptr [rbp + "), ins.op_str)
        # the same program as the crosshair's link (the call just before, in client_cursor)
        self.assertEqual(self.b["crosshair"], self.syms["client/CrosshairObserved"]["rva"])
        self.assertLess(self.b["crosshair"], site)
        self.assertLess(site - self.b["crosshair"], 0x40)

    def test_no_branch_lands_inside_the_links_instruction(self):
        # a mid link moves the 7 bytes at the site: nothing in client_cursor may jump into bytes 1..6 of them
        site = self.b["site"]
        lo, hi = site - 0x4000, site + 0x4000
        for ins in self.disasm(lo, hi):
            if ins.mnemonic.startswith("j") or ins.mnemonic == "call":
                m = re.fullmatch(r"0x([0-9a-f]+)", ins.op_str)
                if m:
                    self.assertFalse(site < int(m[1], 16) < site + 7, hex(ins.address))

    def test_only_the_query_writes_the_result_before_the_link(self):
        # the query's hit store: [rbx] 16 bytes, [rbx + 0x10] 16, [rbx + 0x20] 8, then set = 1 at +valid
        hit = self.syms["client/CursorQueryHit"]
        self.assertTrue(hit["ok"])
        at = hit["rva"]
        img = self.image.img
        window = bytes(img[at:at + 64])
        self.assertTrue(window.startswith(bytes.fromhex("0f 11 13")))
        self.assertIn(bytes.fromhex("c6 43") + bytes([VALID, 1]), window)

    def test_the_transform_builder_reads_the_set_byte_and_the_normal(self):
        # the probe (unscoped, one match): mov rax, [rbp + disp32]; cmp byte [rax + valid], 0; je; movsd xmm0, [rax + normal]
        self.assertTrue(self.syms["@client/CursorTransform.hit"]["ok"])
        lo, hi = self.resolver.text_lo, self.resolver.text_hi
        pattern = bytes([0x80, 0x78, VALID, 0x00, 0x0F, 0x84])
        reads = [m.start() for m in re.finditer(re.escape(pattern), bytes(self.image.img[lo:hi]))]
        builders = [lo + r for r in reads if bytes(self.image.img[lo + r + 10:lo + r + 15]) == bytes([0xF2, 0x0F, 0x10, 0x40, NORMAL])]
        self.assertEqual(1, len(builders))


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Static qualification of kiln.visuals' preview colours (sigdb feature visuals.colors_preview) on every measured client.

python3 -I native/services/visuals/tests/visuals_preview_sigdb_test.py [--client <enshrouded.exe> ...]

The stock character preview (the equipment screen's paper doll, and kiln.preview's own instances) draws a worn piece from
a 0x58-byte appearance record that AppearancePrefix writes and Update reads (docs/re/building.md 3.2.1). kiln.visuals
patches the colours of those records after AppearancePrefix; this test proves, per build and from the executable's own
bytes, that
  - the feature's guards resolve and the captured displacements put the model's GUID at record +0x00, the three colours at
    +0x48, +0x4c, +0x50 and the 'colours present' byte at +0x54, for a record of 0x58 bytes, 24 of them;
  - the producer's stores (decoded with Capstone, not matched) write exactly those places, from the record cursor the loop
    advances by the stride;
  - the consumer (Update's loop over its copy of the options) tests the same byte and reads the same three colours, so what
    the producer stores is what is drawn, and nothing in between looks the dye up again;
  - a changed byte in either end turns the feature off (the fallback: the preview shows the dye).
Requires Capstone. Mutations change an in-memory PE image only; nothing is launched or written.
"""
import argparse
import copy
import hashlib
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))
from capstone import CS_ARCH_X86, CS_MODE_64, Cs  # noqa: E402
from capstone.x86_const import X86_OP_IMM, X86_OP_MEM, X86_OP_REG, X86_REG_R15, X86_REG_RSI  # noqa: E402
from peimg import Image  # noqa: E402
from sides import merged  # noqa: E402
from sigdb_check import Resolver, parse  # noqa: E402

FEATURE = "visuals.colors_preview"
BIN = Path("/mnt/Dongus/kiln-wave/sfi/out/binaries")
BUILDS = {
    "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77": ("26430625", BIN / "client-26430625/enshrouded.exe"),
    "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c": ("27054636", BIN / "client-27054636/enshrouded.exe"),
    "20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d": ("27063612", BIN / "client-27063612/enshrouded.exe"),
    "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33": ("27093864", BIN / "client-27093864/enshrouded.exe"),
    "598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6": ("27234833", BIN / "client-27234833/enshrouded.exe"),
}
# What every measured build shows (the records are one struct; the displacements are signed bytes relative to the cursor).
RECORD = {"stride": 0x58, "count": 24, "base": 0x50, "guid": 0x00, "color0": 0x48, "color1": 0x4C, "color2": 0x50, "flag": 0x54}
UPDATE_COPY = 0x160  # Update's local copy of the options (@preview/Update.layout): record j's bytes start at rbp + 0x160 + 0x58 * j


def signed8(v):
    return v - 256 if v >= 128 else v


def subdoc(doc):
    """The definitions of the feature alone (names it lists, the symbols those scope on, the constants they capture)."""
    feat = doc["features"][FEATURE]
    symbols, pending = {}, list(feat["symbols"])
    while pending:
        name = pending.pop()
        if name in symbols:
            continue
        symbols[name] = doc["symbols"][name]
        for find in doc["symbols"][name]["find"]:
            scope = find.get("scope")
            if scope:
                pending.append(scope["symbol"])
    constants = {n: doc["constants"].get(n, {}) for n in feat["constants"]}
    return {"symbols": symbols, "constants": constants, "features": {FEATURE: feat}}


def changed(image, at, data):
    raw = bytearray(image.img)
    raw[at:at + len(data)] = data
    out = copy.copy(image)
    out.img = bytes(raw)
    return out


def cases(path, sha):
    steam = BUILDS[sha][0]

    class PreviewColorsSigdb(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.image = Image(path)
            cls.doc = subdoc(merged(ROOT / "sigdb/symbols/client.json"))
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()
            cls.decoder = Cs(CS_ARCH_X86, CS_MODE_64)
            cls.decoder.detail = True
            cls.decoder.skipdata = True

        def decode(self, name, size):
            start = self.symbols[name]["rva"]
            return start, [i for i in self.decoder.disasm(self.image.img[start:start + size], start)]

        def value(self, name):
            self.assertTrue(self.constants[name]["ok"], f"{steam}: {name}: {self.constants[name]}")
            return self.constants[name]["value"]

        def test_feature_resolves_and_the_record_is_where_the_guards_say(self):
            self.assertTrue(self.features.get(FEATURE), f"{steam}: {FEATURE} does not resolve: " + str({
                n: r for n, r in self.symbols.items() if not r.get("ok")}) + str({
                n: r for n, r in self.constants.items() if not r.get("ok")}))
            base = self.value("preview/prefix.base")
            self.assertEqual(self.value("preview/prefix.stride"), RECORD["stride"])
            self.assertEqual(self.value("preview/selection.count"), RECORD["count"])
            self.assertEqual(self.value("preview/selection.stride"), 0x30)
            self.assertEqual(base + signed8(self.value("preview/prefix.color0_disp")), RECORD["color0"])
            self.assertEqual(base + signed8(self.value("preview/prefix.color1_disp")), RECORD["color1"])
            self.assertEqual(base, RECORD["color2"], "color2 is stored at [cursor] (the pattern has no displacement byte)")
            self.assertEqual(base + signed8(self.value("preview/prefix.flag_disp")), RECORD["flag"])
            self.assertEqual(base + signed8(self.value("preview/prefix.guid_disp")), RECORD["guid"],
                             "the model's GUID (zero when the slot draws no model) is the record's first 16 bytes")
            self.assertLess(RECORD["flag"], RECORD["stride"])

        def test_the_items_own_colour_fields_are_one_run_the_record_copies(self):
            # the producer reads ItemInfo's isSet, then color2, color0, color1 (kiln.visuals compares these with kiln.types)
            c0, c1, c2 = (self.value(f"preview/item.color{i}") for i in range(3))
            self.assertEqual((c1, c2), (c0 + 4, c0 + 8))
            self.assertEqual(self.value("preview/item.color_set"), c0 + 12)

        def test_the_producers_stores_are_the_four_places(self):
            start, insns = self.decode("preview/AppearancePrefix", 1712)
            stores = {}
            for i in insns:
                if i.mnemonic != "mov" or len(i.operands) != 2:
                    continue
                dst, src = i.operands
                if dst.type == X86_OP_MEM and dst.mem.base == X86_REG_RSI and dst.mem.index == 0:
                    stores.setdefault(dst.mem.disp, []).append((i.address - start, i.size, src.type, src.imm if src.type == X86_OP_IMM else None))
            base = self.value("preview/prefix.base")
            # the item branch's four stores, each exactly once with this displacement (the body-part branch repeats the
            # three colours from a character preset; both write the same record fields)
            for name in ("color0", "color1", "color2", "flag"):
                disp = RECORD[name] - base
                self.assertIn(disp, stores, f"{steam}: no store to [rsi{disp:+#x}] ({name})")
            # the model's GUID: one 16-byte store at the record start (movups [rsi + guid_disp], xmm0), after two 8-byte zero
            # stores at +0 and +8 (an empty record) on the paths that draw no model
            guid_disp = RECORD["guid"] - base
            self.assertIn(guid_disp, stores, f"{steam}: no store to the record's GUID [rsi{guid_disp:+#x}]")
            self.assertEqual(sum(1 for s in stores[guid_disp] if s[2] == X86_OP_IMM and s[3] == 0), 1,
                             f"{steam}: the empty-record zero store at the GUID: {stores[guid_disp]}")
            flags = stores[RECORD["flag"] - base]
            self.assertTrue(any(s[2] == X86_OP_IMM and s[3] == 1 for s in flags), f"{steam}: the flag byte is never set to 1: {flags}")
            # the cursor: starts at the record pointer + base and advances by the stride (add rsi, 0x50 ... add rsi, 0x58)
            adds = [(i.address - start, i.operands[1].imm) for i in insns
                    if i.mnemonic == "add" and len(i.operands) == 2 and i.operands[0].type == X86_OP_REG and
                    i.operands[0].reg == X86_REG_RSI and i.operands[1].type == X86_OP_IMM]
            self.assertEqual(sorted(v for _, v in adds), sorted([base, RECORD["stride"]]), f"{steam}: rsi adds {adds}")
            first = min(a for a, _ in adds)
            self.assertEqual(dict(adds)[first], base, f"{steam}: the cursor's first step is the base")
            # the cursor is loaded from the out pointer the caller passed (rcx, parked in its home slot [rsp+0x110]):
            # `mov rsi, [rsp + 0x110]` right before `add rsi, base`
            before = [i for i in insns if i.address - start < first][-8:]
            loads = [i for i in before if i.mnemonic == "mov" and i.op_str.startswith("rsi, qword ptr [rsp + 0x110]")]
            self.assertTrue(loads, f"{steam}: rsi is not loaded from the out pointer's home slot before the loop")

        def test_the_consumer_reads_the_same_four_places(self):
            start, insns = self.decode("preview/Update", 4815)
            by_addr = {i.address - start: i for i in insns}
            leas = [i for i in insns if i.mnemonic == "lea" and i.op_str.startswith("r15, [rbp + ")]
            self.assertEqual(len(leas), 1, f"{steam}: the walk's start (lea r15, [rbp + L + 0x54]) is not unique")
            walk = int(leas[0].op_str.rsplit("+ ", 1)[1].rstrip("]"), 16)
            self.assertEqual(walk, UPDATE_COPY + RECORD["flag"], f"{steam}: r15 does not start at the first record's flag byte")
            reads = {}
            for i in insns:
                for op in i.operands:
                    if op.type == X86_OP_MEM and op.mem.base == X86_REG_R15 and op.mem.index == 0:
                        reads.setdefault(op.mem.disp, []).append((i.address - start, i.mnemonic))
            # [r15] the flag (a compare), [r15-0xc] color0 and color1 (one 8-byte load), [r15-4] color2
            self.assertTrue(any(m == "cmp" for _, m in reads.get(0, [])), f"{steam}: no compare of the flag byte: {reads.get(0)}")
            self.assertTrue(any(m == "movsd" for _, m in reads.get(RECORD["color0"] - RECORD["flag"], [])), f"{steam}: no 8-byte read of color0/color1")
            self.assertTrue(any(m == "mov" for _, m in reads.get(RECORD["color2"] - RECORD["flag"], [])), f"{steam}: no read of color2")
            # and the loop advances by the stride the producer writes with
            steps = [i.operands[1].imm for i in insns if i.mnemonic == "add" and len(i.operands) == 2 and
                     i.operands[0].type == X86_OP_REG and i.operands[0].reg == X86_REG_R15 and i.operands[1].type == X86_OP_IMM]
            self.assertEqual(steps, [RECORD["stride"]], f"{steam}: r15's steps {steps}")
            self.assertTrue(by_addr)

        def test_a_changed_byte_at_either_end_turns_the_feature_off(self):
            # the first byte of each captured displacement and of each consumer displacement: the guards must notice
            for scope_name, pattern_index, capture in (
                ("@preview/AppearancePrefix.colors", 1, "preview/prefix.color0_disp"),
                ("@preview/AppearancePrefix.colors", 1, "preview/prefix.flag_disp"),
                ("@preview/AppearancePrefix.colors", 0, "preview/prefix.base"),
                ("@preview/AppearancePrefix.colors", 2, "preview/prefix.guid_disp"),
                ("@preview/Update.colors", 1, None),
                ("@preview/Update.colors", 0, None),
            ):
                find = self.doc["symbols"][scope_name]["find"][pattern_index]
                scope = find["scope"]
                lo = self.symbols[scope["symbol"]]["rva"]
                hits = Resolver(self.image, {}).scan(parse(find["pattern"])[0], lo, lo + scope["size"])
                self.assertEqual(len(hits), 1, f"{steam}: {scope_name}[{pattern_index}] is not unique in its function: {hits}")
                holes = parse(find["pattern"])[1]
                if capture:
                    at = hits[0] + next(off for name, kind, off in holes if name == capture)
                else:
                    at = hits[0] + 3  # inside the literal run
                _, _, features = Resolver(changed(self.image, at, bytes([self.image.img[at] ^ 1])), self.doc).run()
                self.assertFalse(features.get(FEATURE), f"{steam}: flipping a byte of {scope_name}[{pattern_index}] left {FEATURE} on")

    PreviewColorsSigdb.__name__ = f"PreviewColorsSigdb_{steam}"
    PreviewColorsSigdb.__qualname__ = PreviewColorsSigdb.__name__
    return PreviewColorsSigdb


def load(clients):
    suite = unittest.TestSuite()
    for sha, (steam, default) in BUILDS.items():
        path = next((Path(c) for c in clients if hashlib.sha256(Path(c).read_bytes()).hexdigest() == sha), None) if clients else default
        if path is None or not path.is_file():
            if clients:
                continue
            suite.addTest(unittest.FunctionTestCase(lambda s=steam, p=default: (_ for _ in ()).throw(unittest.SkipTest(f"client {s}: {p} is not on this machine"))))
            continue
        suite.addTests(unittest.defaultTestLoader.loadTestsFromTestCase(cases(path, sha)))
    return suite


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--client", action="append", default=[], help="a measured client exe (default: the five under /mnt/Dongus/kiln-wave/sfi/out/binaries)")
    args = ap.parse_args()
    result = unittest.TextTestRunner(verbosity=2).run(load(args.client))
    sys.exit(0 if result.wasSuccessful() else 1)

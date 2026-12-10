# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for kiln.gameplay.hammer (sigdb feature gameplay.blueprint_material,
sigdb/symbols/server.d/gameplay-hammer.json, docs/re/building.md "The hammer's material"); these tests never execute a game
binary.

gameplay/PlaceBlueprint (the building core's placement of a hammer shape: rcx = the building op, rdx = the placement
record, r8d = the shape item) keeps the op in rsi for its whole body, finds the material item's ItemInfo (r14), loads its
voxel material (movzx eax, byte [r14 + gameplay/blueprint.material_id]) and keeps it for the write path. Kiln's link is
the instruction right after that load (xor edi, edi; mov [rbp + disp32], al): it reads the placing player at
rsi + gameplay/op.player and replaces eax with that player's material. The same code is in the dedicated server and in
the client exe (a host's server world). The exe's sha256 picks the build's reviewed places (BUILDS); run once per exe:

    KILN_HAMMER_EXE=<read-only copy of enshrouded.exe or enshrouded_server.exe of a reviewed build> \\
        python3 -I tools/sigport/tests/test_gameplay_hammer.py
"""
import hashlib
import json
import os
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from peimg import Image
from sides import merged
from sigdb_check import Resolver, parse
from game_functions import symbols_bound_in

ROOT = Path(__file__).resolve().parents[3]
ENV = "KILN_HAMMER_EXE"
FRAGMENT = ROOT / "sigdb/symbols/server.d/gameplay-hammer.json"
SERVICE = ROOT / "native/services/gameplay/hammer.cpp"
FEATURE = "gameplay.blueprint_material"
# Per build: the side, PlaceBlueprint, the link, op.player and the item's material offset.
BUILDS = {
    "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77": dict(  # client 26430625
        side="client", place=0x48E6F0, site=0x48EA55, player=0x14C, material=0x454),
    "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c": dict(  # client 27054636
        side="client", place=0x493FD0, site=0x494335, player=0x13C, material=0x458),
    "20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d": dict(  # client 27063612
        side="client", place=0x493FD0, site=0x494335, player=0x13C, material=0x458),
    "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33": dict(  # client 27093864
        side="client", place=0x494100, site=0x494465, player=0x13C, material=0x458),
    "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2": dict(  # server 26430253
        side="server", place=0x225C10, site=0x225F75, player=0x14C, material=0x454),
    "d6037fd60049a7f4a596f8d5015441e27ffa8d607893ed57231d8cb1c08a3605": dict(  # server 27054986
        side="server", place=0x229490, site=0x2297F5, player=0x13C, material=0x458),
    "3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956": dict(  # server 27094742
        side="server", place=0x229490, site=0x2297F5, player=0x13C, material=0x458),
}


class HammerDefinitions(unittest.TestCase):
    """What needs no exe: the fragment's shape and the service's exact scope."""

    def test_the_feature_names_every_symbol_and_constant_it_needs(self):
        doc = json.loads(FRAGMENT.read_text())
        self.assertEqual("server", doc["side"])
        feature = doc["features"][FEATURE]
        self.assertEqual(sorted([*doc["symbols"], "gameplay/PlaceBlueprint"]), sorted(feature["symbols"]))
        self.assertEqual(sorted([*doc["constants"], "gameplay/op.player"]), sorted(feature["constants"]))
        for name in doc["constants"]:  # captured per build, never fixed
            self.assertNotIn("value", doc["constants"][name], name)

    def test_the_service_reads_exactly_the_features_names(self):
        # S5: the link's file reads the feature, its site and its two constants, nothing else of sigdb
        code = SERVICE.read_text()
        self.assertIn(f'kFeature = "{FEATURE}"', code)
        # the site comes through kiln.gate.functions (gameplay.placeBlueprint's tap), no raw symbol lookup is left
        self.assertEqual([], re.findall(r'symbol\(kstr\("([^"]+)"\)', code))
        self.assertEqual({"gameplay/PlaceBlueprintMaterial"}, symbols_bound_in(code))
        self.assertEqual(["gameplay/op.player", "gameplay/blueprint.material_id"],
                         re.findall(r'constant\(kstr\("([^"]+)"\)', code))
        users = sorted(str(p.relative_to(ROOT)) for p in (ROOT / "native").rglob("*.[ch]pp")
                       if "gameplay/blueprint.material_id" in p.read_text(errors="replace"))
        self.assertEqual(["native/services/gameplay/hammer.cpp"], users)

    def test_both_compositions_declare_it(self):
        for side in ("server", "client"):
            self.assertIn(FEATURE, merged(ROOT / f"sigdb/symbols/{side}.json").get("features", {}), side)


class HammerSignatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        exe = os.environ.get(ENV)
        if not exe:
            raise unittest.SkipTest(f"set {ENV} to a read-only copy of a reviewed exe")
        cls.exe = Path(exe)
        cls.sha = hashlib.sha256(cls.exe.read_bytes()).hexdigest()
        if cls.sha not in BUILDS:
            raise unittest.SkipTest(f"{exe} is no build these checks were reviewed on")
        cls.b = BUILDS[cls.sha]
        cls.image = Image(cls.exe)
        cls.resolver = Resolver(cls.image, merged(ROOT / f"sigdb/symbols/{cls.b['side']}.json"))
        cls.syms, cls.consts, cls.features = cls.resolver.run()

    def disasm(self, lo, hi):
        import capstone
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        md.detail = True
        return list(md.disasm(bytes(self.image.img[lo:hi]), lo))

    def test_the_feature_resolves_at_the_reviewed_places(self):
        self.assertTrue(self.features.get(FEATURE))
        self.assertEqual(self.b["place"], self.syms["gameplay/PlaceBlueprint"]["rva"])
        self.assertEqual(self.b["site"], self.syms["gameplay/PlaceBlueprintMaterial"]["rva"])
        self.assertTrue(self.syms["@gameplay/PlaceBlueprint.op"]["ok"])
        self.assertEqual(self.b["player"], self.consts["gameplay/op.player"]["value"])
        self.assertEqual(self.b["material"], self.consts["gameplay/blueprint.material_id"]["value"])

    def test_every_symbol_matches_once_in_its_scope(self):
        doc = json.loads(FRAGMENT.read_text())
        for name, definition in doc["symbols"].items():
            for strategy in definition["find"]:
                lo = self.syms[strategy["scope"]["symbol"]]["rva"]
                hi = lo + strategy["scope"]["size"]
                self.assertEqual(1, len(self.resolver.scan(parse(strategy["pattern"])[0], lo, hi)), name)

    def test_the_link_stands_after_the_material_load_with_relocatable_bytes(self):
        site = self.b["site"]
        before = self.disasm(site - 8, site)
        self.assertEqual(1, len(before))
        self.assertEqual(("movzx", f"eax, byte ptr [r14 + {hex(self.b['material'])}]"), (before[0].mnemonic, before[0].op_str))
        xor, mov = self.disasm(site, site + 8)
        self.assertEqual(("xor", "edi, edi"), (xor.mnemonic, xor.op_str))
        self.assertEqual("mov", mov.mnemonic)
        self.assertTrue(re.fullmatch(r"byte ptr \[rbp \+ 0x[0-9a-f]+\], al", mov.op_str), mov.op_str)

    def test_rsi_is_the_op_from_the_prologue_to_the_link(self):
        place, site = self.b["place"], self.b["site"]
        writes = []
        for ins in self.disasm(place, site):
            written = {ins.reg_name(r) for r in ins.regs_access()[1]}
            if written & {"rsi", "esi", "si", "sil"}:
                writes.append((ins.mnemonic, ins.op_str))
        self.assertEqual([("mov", "rsi, rcx")], writes)

    def test_no_branch_lands_inside_the_links_bytes(self):
        place, site = self.b["place"], self.b["site"]
        for ins in self.disasm(place, place + 0x1800):
            if ins.mnemonic.startswith("j") or ins.mnemonic == "call":
                m = re.fullmatch(r"0x([0-9a-f]+)", ins.op_str)
                if m:
                    self.assertFalse(site < int(m[1], 16) < site + 8, hex(ins.address))

    def test_the_links_local_feeds_the_voxel_edit_and_the_other_reads_are_known(self):
        # PlaceBlueprint reads the item's material byte three times: the link's load (its local becomes the voxel edit's
        # material argument), a lookup of the material for the placement's output record (effects; the item's own
        # material, as under ATE's Material Overlay), and a terrain test ((m - 1) <= 0x7e). Only the first is replaced.
        place, site = self.b["place"], self.b["site"]
        ins = self.disasm(place, place + 0x1800)
        field = f"[r14 + {hex(self.b['material'])}]"
        loads = [(i.address, i.mnemonic, i.op_str) for i in ins if field in i.op_str]
        self.assertEqual(3, len(loads), loads)
        self.assertEqual((site - 8, "movzx", f"eax, byte ptr {field}"), loads[0])
        self.assertEqual(("movzx", f"edx, byte ptr {field}"), loads[1][1:])
        self.assertEqual(("movzx", f"eax, byte ptr {field}"), loads[2][1:])
        k = next(n for n, i in enumerate(ins) if i.address == loads[2][0])
        self.assertEqual([("dec", "al"), ("cmp", "al, 0x7e")], [(i.mnemonic, i.op_str) for i in ins[k + 1:k + 3]])
        # the link's local: stored once (site + 2), read once, into the voxel edit's stack argument before its call
        local = re.fullmatch(r"byte ptr \[rbp \+ (0x[0-9a-f]+)\], al", ins[[i.address for i in ins].index(site + 2)].op_str)[1]
        uses = [(n, i) for n, i in enumerate(ins) if f"[rbp + {local}]" in i.op_str]
        self.assertEqual(2, len(uses))
        n, read = uses[1]
        self.assertEqual(("movzx", f"eax, byte ptr [rbp + {local}]"), (read.mnemonic, read.op_str))
        after = ins[n + 1:n + 20]
        stores = [i for i in after if re.fullmatch(r"byte ptr \[rsp \+ 0x[0-9a-f]+\], al", i.op_str)]
        self.assertEqual(1, len(stores))
        self.assertTrue(any(i.mnemonic == "call" for i in after[after.index(stores[0]):]))


if __name__ == "__main__":
    unittest.main()

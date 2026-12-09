# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for the ingredient rows' "available" count (feature stations.stock_ui); these tests
never execute a game binary.

The count is UiAvailableCount(item, inventory view, stock map). Kiln raises it at the production station's row widget
(two calls) and, since GitHub issue 132, in the crafting menu: the ingredient list's own call (which adds the game's
count of the view's fixed slot table right after) and the per-option count of the menu's ingredient row. These are game
UI code, so they exist only in the client build; the dedicated server has none of them.

The option count has two shapes (0.2.0-dev.32.14). Client 26430625 calls UiAvailableCount there (the site is the call's
return). Clients 27054636, 27063612 and 27093864 inline it: behind the menu list's stock flag the row adds the bag's
stacks and, in a base, the base stock map's u16 for the item, without the flag the bag alone, and every path meets at one
join where edi holds the count; the site is that join, where kiln-items puts a mid hook. Checked per build: the sites,
the call's returns, that the inlined count is UiAvailableCount's own (its bag loop, its in-base byte, its map lookup),
that every path of it reaches the join and that nothing jumps into the join's relocated bytes (Capstone).

    KILN_STOCK_UI_CLIENT_EXES=<26430625 copy>:<27054636 copy>:<27063612 copy>:<27093864 copy> \\
    KILN_STOCK_UI_SERVER_EXES=<enshrouded_server.exe copy>[:...] \\
        python3 -I tools/sigport/tests/test_stations_stock_ui.py
(any subset, any order; each client is matched to its build by its sha256. Without the variables the copies under
/mnt/Dongus/kiln-wave/sfi/out/binaries are read when they exist. KILN_STOCK_UI_CLIENT_EXE / KILN_STOCK_UI_SERVER_EXE,
one exe each, still work.)
"""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from peimg import Image
from sides import merged
from sigdb_check import Resolver, parse

ROOT = Path(__file__).resolve().parents[3]
BIN = Path("/mnt/Dongus/kiln-wave/sfi/out/binaries")
FRAGMENT = ROOT / "sigdb/symbols/client.d/stations-fill-ui.json"
# build -> (sha256, the option count's shape, the count, the factory row widget's two returns, the crafting menu's list
# return, its option count site (a return, or the inlined count's join), the fixed slots)
BUILDS = {
    26430625: ("5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77", "call",
               0xd397d0, 0xbb19b8, 0xbb280a, 0xbf5095, 0xbf352c, 0xd39430),
    27054636: ("9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c", "inline",
               0xd51cc0, 0xbbc7d8, 0xbbd62a, 0xbffb15, 0xbfdfac, 0xd51920),
    27063612: ("20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d", "inline",
               0xd51b70, 0xbbc788, 0xbbd5da, 0xbffab5, 0xbfdf4c, 0xd517d0),
    27093864: ("12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33", "inline",
               0xd52200, 0xbbcce8, 0xbbdb3a, 0xc00025, 0xbfe4bc, 0xd51e60),
    27234833: ("598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6", "inline",
               0xd52480, 0xbbcf68, 0xbbddba, 0xc002a5, 0xbfe73c, 0xd520e0),
}
NAMES = ("stations/client.UiAvailableCount", "stations/client.AvailableRowRet1", "stations/client.AvailableRowRet2",
         "stations/client.AvailableListRet", "stations/client.AvailableOptionRet", "stations/client.UiFixedSlotsCount")
CONSTANTS = {"stations/client.menu.stock_flag": 0x25, "stations/client.option.menu_slot": 0x658}  # every measured client
BLOCK = 296  # the inlined count's strategy: from the flag test to the join
RELOCATED = 11  # the join's two instructions a mid hook moves (mov r12d,[r14+0x28]; mov rax,[r15+0xc8])
SERVERS = (26430253, 27054986, 27094742, 27235125)


def exes(many, one, defaults):
    listed = [p for p in os.environ.get(many, "").split(os.pathsep) if p] + ([os.environ[one]] if os.environ.get(one) else [])
    return listed or [str(p) for p in defaults if p.is_file()]


def clients():
    out = []
    for path in exes("KILN_STOCK_UI_CLIENT_EXES", "KILN_STOCK_UI_CLIENT_EXE",
                     [BIN / f"client-{b}/enshrouded.exe" for b in BUILDS]):
        sha = hashlib.sha256(Path(path).read_bytes()).hexdigest()
        build = next((b for b, row in BUILDS.items() if row[0] == sha), None)
        if build is None:
            raise AssertionError(f"{path} is not a measured client build ({sha[:8]})")
        out.append((build, Image(path)))
    return out


def call_target(image, ret):
    """The target of the rel32 call that ends at `ret` (its return address), or None when no call ends there."""
    call = ret - 5
    if image.img[call] != 0xE8:
        return None
    return ret + struct.unpack_from("<i", image.img, call + 1)[0]


def rel_call(image, at):
    assert image.img[at] == 0xE8, hex(at)
    return at + 5 + struct.unpack_from("<i", image.img, at + 1)[0]


def capstone():
    try:
        from capstone import Cs, CS_ARCH_X86, CS_MODE_64
    except ImportError:
        return None
    return Cs(CS_ARCH_X86, CS_MODE_64)


def chunks(image, lo, hi):
    """The .pdata ranges (begin, end) that overlap [lo, hi)."""
    va, size = image.sections[".pdata"]
    out = set()
    for i in range(va, va + size - 11, 12):
        begin, end = struct.unpack_from("<II", image.img, i)
        if begin and end > lo and begin < hi:
            out.add((begin, end))
    return sorted(out)


def branch_target(insn):
    if not (insn.mnemonic.startswith("j") or insn.mnemonic == "call"):
        return None
    try:
        return int(insn.op_str, 16)
    except ValueError:
        return None


class StockUiSignatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.clients = clients()
        cls.definitions = json.loads(FRAGMENT.read_text())

    def each(self):
        if not self.clients:
            self.skipTest("no client copy: set KILN_STOCK_UI_CLIENT_EXES")
        for build, image in self.clients:
            sha, shape, *sites = BUILDS[build]
            yield build, image, shape, dict(zip(NAMES, sites))

    def test_the_feature_names_every_site_and_both_constants(self):
        feature = self.definitions["features"]["stations.stock_ui"]
        self.assertEqual(set(NAMES), set(feature["symbols"]))
        self.assertEqual(set(CONSTANTS), set(feature["constants"]))
        self.assertEqual(set(CONSTANTS), set(self.definitions["constants"]))

    def test_client_sites_resolve_once_each_at_the_measured_addresses(self):
        for build, image, shape, sites in self.each():
            resolver = Resolver(image, merged(ROOT / "sigdb/symbols/client.json"))
            syms, consts, features = resolver.run()
            self.assertTrue(features.get("stations.stock_ui"), build)
            for name, rva in sites.items():
                self.assertTrue(syms[name]["ok"], (build, name, syms[name]))
                self.assertEqual(rva, syms[name]["rva"], (build, name))
            for name, value in CONSTANTS.items():
                self.assertTrue(consts[name]["ok"] and consts[name]["value"] == value, (build, name, consts[name]))
            # every strategy matches at most once; exactly one strategy of each symbol matches on each build
            for name, definition in self.definitions["symbols"].items():
                hits = [len(resolver.scan(parse(s["pattern"])[0], resolver.text_lo, resolver.text_hi)) for s in definition["find"]]
                self.assertTrue(all(n <= 1 for n in hits) and sum(hits) == 1, (build, name, hits))
            option = self.definitions["symbols"]["stations/client.AvailableOptionRet"]["find"]
            matched = [i for i, s in enumerate(option) if resolver.scan(parse(s["pattern"])[0], resolver.text_lo, resolver.text_hi)]
            self.assertEqual([0 if shape == "call" else 1], matched, build)

    def test_the_call_sites_are_returns_of_the_count_and_the_inlined_one_is_not(self):
        for build, image, shape, sites in self.each():
            count = sites["stations/client.UiAvailableCount"]
            for name in ("stations/client.AvailableRowRet1", "stations/client.AvailableRowRet2", "stations/client.AvailableListRet"):
                self.assertEqual(count, call_target(image, sites[name]), (build, name))
            option = sites["stations/client.AvailableOptionRet"]
            if shape == "call":
                self.assertEqual(count, call_target(image, option), build)
            else:  # kiln-items tells the shapes apart by this: no call to the count ends at the join
                self.assertNotEqual(count, call_target(image, option), build)

    def test_the_list_adds_the_fixed_slots_of_the_same_view_and_item_after_its_count(self):
        # 26430625: bf5090 call count(ecx=ebx item, rdx=rsi view, r8 map) / bf5095 mov edi,eax / ... / bf50dc mov rdx,rsi;
        # mov ecx,ebx; call fixed / ... add edi,eax: the row shows count + fixed. The same code on every measured client.
        for build, image, shape, sites in self.each():
            ret = sites["stations/client.AvailableListRet"]
            self.assertEqual(bytes.fromhex("48 8B D6 8B CB"), image.img[ret - 10:ret - 5], build)
            self.assertEqual(bytes.fromhex("8B F8"), image.img[ret:ret + 2], build)
            fixed_call = ret + 0x4c
            self.assertEqual(bytes.fromhex("48 8B D6 8B CB E8"), image.img[fixed_call - 5:fixed_call + 1], build)
            self.assertEqual(sites["stations/client.UiFixedSlotsCount"], rel_call(image, fixed_call), build)
            self.assertIn(bytes.fromhex("03 F8"), image.img[fixed_call + 5:fixed_call + 0x14], build)  # add edi,eax
            # the fixed slot table: +0x290 present, 24 view indices at +0x230, 72-byte views at +0x2d8 (count +0x2e0)
            fixed = sites["stations/client.UiFixedSlotsCount"]
            self.assertEqual(bytes.fromhex("80 BA 90 02 00 00 00"), image.img[fixed + 0x1c:fixed + 0x23], build)
            self.assertEqual(bytes.fromhex("0F 10 82 30 02 00 00"), image.img[fixed + 0x29:fixed + 0x30], build)

    def test_the_menu_sites_read_the_bag_and_base_stock_map_behind_the_lists_flag(self):
        for build, image, shape, sites in self.each():
            # the list: cmp byte [r12+0x25],0 ... add r8,0x2000 (G38UiPlayData+0x2000, the map the factory rows pass)
            ret = sites["stations/client.AvailableListRet"]
            self.assertEqual(bytes.fromhex("41 80 7C 24 25 00"), image.img[ret - 0x3c:ret - 0x36], build)
            self.assertEqual(bytes.fromhex("49 81 C0 00 20 00 00"), image.img[ret - 0x11:ret - 0xa], build)
            option = sites["stations/client.AvailableOptionRet"]
            if shape == "call":  # mov rdx,[rbp+0x658]; ...; cmp byte [rdx+0x25],0 ... add r8,0x2000
                self.assertEqual(bytes.fromhex("48 8B 95 58 06 00 00"), image.img[option - 0x3b:option - 0x34], build)
                self.assertEqual(bytes.fromhex("80 7A 25 00"), image.img[option - 0x2d:option - 0x29], build)
                self.assertEqual(bytes.fromhex("49 81 C0 00 20 00 00"), image.img[option - 0xe:option - 0x7], build)
            else:  # mov rdx,[rbp+0x658]; ...; cmp byte [rdx+0x25],0; ... lea r11,[G38UiPlayData+0x2000]; mov eax,[rsi]
                block = option - BLOCK
                self.assertEqual(bytes.fromhex("48 8B 95 58 06 00 00"), image.img[block:block + 7], build)
                self.assertEqual(bytes.fromhex("80 7A 25 00"), image.img[block + 0xe:block + 0x12], build)
                self.assertEqual(bytes.fromhex("4C 8D 98 00 20 00 00 8B 06"), image.img[block + 0x31:block + 0x3a], build)

    def test_the_inlined_count_is_the_counts_own_and_every_path_reaches_the_join(self):
        cs = None
        for build, image, shape, sites in self.each():
            if shape != "inline":
                continue
            count, join = sites["stations/client.UiAvailableCount"], sites["stations/client.AvailableOptionRet"]
            block, raw = join - BLOCK, image.img
            body = raw[block:join + 15]
            # the bag loop: the view's stack count +0x10, its 72-byte stacks at +0x2d8 (item +8, count +0x10), indices +8
            for code in ("4C 8B 4A 10", "4C 8B 92 D8 02 00 00", "48 8B 52 08", "43 39 44 C2 08", "43 03 5C C2 10"):
                self.assertIn(bytes.fromhex(code), body, (build, code))
            self.assertIn(bytes.fromhex("4C 8B 92 D8 02 00 00"), raw[count:count + 0x40], build)
            # in a base: the same byte of G38UiPlayData as UiAvailableCount's, then the same stock map lookup
            at = body.find(bytes.fromhex("80 B8"))
            mine = raw[count:count + 0xa0].find(bytes.fromhex("40 38 B8"))
            self.assertTrue(at > 0 and mine > 0, build)
            self.assertEqual(body[at + 2:at + 6], raw[count + mine + 3:count + mine + 7], build)
            call = body.find(bytes.fromhex("49 8B CB E8")) + 3
            mine = raw[count:count + 0xa0].find(bytes.fromhex("49 8B CB E8")) + 3
            self.assertEqual(rel_call(image, count + mine), rel_call(image, block + call), build)
            # every branch of the block stays in it or lands on the join; the bag-only loop falls through into the join
            cs = cs or capstone()
            if cs is None:
                continue
            insns = list(cs.disasm(bytes(raw[block:join]), block))
            self.assertEqual(join, insns[-1].address + insns[-1].size, build)
            self.assertTrue(insns[-1].mnemonic == "jne", build)
            for insn in insns:
                target = branch_target(insn)
                if target is None or insn.mnemonic == "call":
                    continue
                self.assertTrue(block <= target < join or target == join, (build, hex(insn.address), insn.op_str))
            joins = [i.address for i in insns if branch_target(i) == join]
            # behind the flag: no view, not in a base, not in the map, in the map; the bag alone: no view, no stacks
            self.assertEqual(6, len(joins), (build, [hex(a) for a in joins]))
            # the join: mov r12d,[r14+0x28]; mov rax,[r15+0xc8] (11 bytes, nothing rip-relative), then cmp edi,r12d
            head = list(cs.disasm(bytes(raw[join:join + 16]), join))
            self.assertEqual(["mov", "mov", "cmp"], [i.mnemonic for i in head[:3]], build)
            self.assertEqual(join + RELOCATED, head[2].address, build)
            self.assertEqual("edi, r12d", head[2].op_str, build)
            self.assertNotIn("rip", head[0].op_str + head[1].op_str, build)

    def test_nothing_jumps_into_the_relocated_bytes_of_a_mid_hook_site(self):
        cs = capstone()
        if cs is None:
            self.skipTest("Capstone is not installed")
        for build, image, shape, sites in self.each():
            if shape != "inline":
                continue
            join = sites["stations/client.AvailableOptionRet"]
            seen = 0
            for begin, end in chunks(image, join - 0x3000, join + 0x3000):
                for insn in cs.disasm(bytes(image.img[begin:end]), begin):
                    seen += 1
                    target = branch_target(insn)
                    self.assertFalse(target is not None and join < target < join + RELOCATED, (build, hex(insn.address)))
            self.assertGreater(seen, 1000, build)

    def test_the_server_build_has_none_of_the_client_ui_sites(self):
        servers = exes("KILN_STOCK_UI_SERVER_EXES", "KILN_STOCK_UI_SERVER_EXE",
                       [BIN / f"server-{b}/enshrouded_server.exe" for b in SERVERS])
        if not servers:
            self.skipTest("no server copy: set KILN_STOCK_UI_SERVER_EXES")
        for path in servers:
            resolver = Resolver(Image(path), merged(ROOT / "sigdb/symbols/server.json"))
            for name, definition in self.definitions["symbols"].items():
                for strategy in definition["find"]:
                    self.assertEqual(0, len(resolver.scan(parse(strategy["pattern"])[0], resolver.text_lo, resolver.text_hi)),
                                     (path, name))


if __name__ == "__main__":
    unittest.main()

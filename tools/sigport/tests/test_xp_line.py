# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for Kiln's notices in the game's own HUD (Living Legends #41; sigdb features ui.hud.lines
and ui.hud.banner in sigdb/symbols/client.d/ui-game-hud.json; docs/re/game-ui.md "The HUD's experience line").
These tests never execute a game binary.

NoticePlace.GameLine: kiln-core's mid hooks on LootLogWindow's two calls of the game's experience line (XpLineUpdate at
0xc240f1, XpLineDraw at 0xc2442f) open the +XP column for Kiln's own lines and draw them the way XpLineDraw draws its
label. NoticePlace.Banner: a centre message pushed like the game's door-unlocked message (type 9). The checks pin what
that rests on in client 26430625: each site and function matches exactly once, the anchors ("LootLog", "lootLogRoot",
"xpEntry", "%s %+d") have one code reference each, the update's answer is the bool the draw call is gated by, the label
recipe's calls, the centre ring's layout and that type 9 is drawn by the celebratory drawer.

    KILN_XP_LINE_CLIENT_EXE=<read-only copy of enshrouded.exe 26430625> \\
    KILN_XP_LINE_SERVER_EXE=<read-only copy of enshrouded_server.exe 26430253> \\
        python3 -I -m unittest discover -s tools/sigport/tests -p test_xp_line.py
"""
import copy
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
ENV = "KILN_XP_LINE_CLIENT_EXE"
SERVER_ENV = "KILN_XP_LINE_SERVER_EXE"
SHA = "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77"  # client 26430625
FRAGMENT = ROOT / "sigdb/symbols/client.d/ui-game-hud.json"
LINES, BANNER = "ui.hud.lines", "ui.hud.banner"
# client 26430625
LOOT_LOG = 0xC23DD0       # the HUD's window "LootLog"
UPDATE_CALL = 0xC240F1    # call XpLineUpdate(state) -> bool
DRAW_CALL = 0xC2442F      # call XpLineDraw(state), only when the answer was true
XP_UPDATE = 0xD99160
XP_DRAW = 0xCF9DA0
CHILD_FRAME = 0xA3CBD0
PLATE = 0xB82D20
MARGINS_FN = 0x11CF100
MARGINS = 0x1D92140
CENTER_PUSH = 0xD92B30
CENTER_MESSAGES = 0xB6E180  # "doCenterMessage": pops the ring, one drawer per type
CELEBRATORY = 0xCFDBE0      # drawCelebratoryMessage: types 0, 1, 9, 10
NATIVE_TEXT_LINE, NATIVE_TEXT_DRAW, FRAME_END = 0xB1DA10, 0xB25160, 0xA40080


class XpLineDefinitions(unittest.TestCase):
    """What needs no exe: the fragment's shape and the composition."""

    def test_both_features_are_client_only_and_name_their_sites(self):
        doc = json.loads(FRAGMENT.read_text())
        self.assertEqual("client", doc["side"])
        self.assertNotIn("extends", doc)
        lines = doc["features"][LINES]["symbols"]
        for name in ("ui/LootLogXpUpdateCall", "ui/LootLogXpDrawCall", "ui/UiChildFrame", "ui/UiPlate", "@ui/XpLineDraw.label",
                     "@ui/XpLineDraw.entry", "@ui/LootLogWindow.root", "ui/NativeTextLine", "ui/NativeTextDraw", "ui/UiFrameEnd"):
            self.assertIn(name, lines)
        banner = doc["features"][BANNER]["symbols"]
        for name in ("ui/LootLogXpUpdateCall", "ui/CenterMessagePush", "@ui/CenterDoorPush"):
            self.assertIn(name, banner)

    def test_the_server_composition_has_neither(self):
        doc = merged(ROOT / "sigdb/symbols/server.json")
        self.assertNotIn(LINES, doc.get("features", {}))
        self.assertNotIn(BANNER, doc.get("features", {}))
        self.assertNotIn("ui/LootLogXpUpdateCall", doc.get("symbols", {}))


class XpLineSignatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        exe = os.environ.get(ENV)
        if not exe:
            raise unittest.SkipTest(f"set {ENV} to a read-only copy of enshrouded.exe 26430625")
        cls.exe = Path(exe)
        cls.image = Image(cls.exe)
        cls.doc = merged(ROOT / "sigdb/symbols/client.json")
        cls.resolver = Resolver(cls.image, cls.doc)
        cls.syms, cls.consts, cls.features = cls.resolver.run()

    def at(self, rva, n):
        return bytes(self.image.img[rva:rva + n])

    def target(self, call):
        self.assertIn(self.image.img[call], (0xE8, 0xE9))
        return call + 5 + struct.unpack_from("<i", self.image.img, call + 1)[0]

    def lea_target(self, ins):
        return ins + 7 + struct.unpack_from("<i", self.image.img, ins + 3)[0]

    def references(self, rva):
        """Code addresses of every `lea r64, [rip+disp32]` that names rva."""
        img, lo, hi = self.image.img, self.resolver.text_lo, self.resolver.text_hi
        out = []
        i = lo
        while True:
            i = img.find(b"\x8d", i, hi)
            if i < 0:
                break
            if img[i - 1] in (0x48, 0x4C) and (img[i + 1] & 0xC7) == 0x05:
                if i - 1 + 7 + struct.unpack_from("<i", img, i + 2)[0] == rva:
                    out.append(i - 1)
            i += 1
        return out

    def test_exact_build(self):
        self.assertEqual(SHA, hashlib.sha256(self.exe.read_bytes()).hexdigest())

    def test_both_features_resolve_to_the_sites_of_the_notes(self):
        self.assertTrue(self.features.get(LINES))
        self.assertTrue(self.features.get(BANNER))
        want = {"ui/LootLogWindow": LOOT_LOG, "ui/LootLogXpUpdateCall": UPDATE_CALL, "ui/LootLogXpDrawCall": DRAW_CALL,
                "ui/XpLineUpdate": XP_UPDATE, "ui/XpLineDraw": XP_DRAW, "ui/UiChildFrame": CHILD_FRAME, "ui/UiPlate": PLATE,
                "ui/UiNodeMargins": MARGINS_FN, "ui/XpLabelMargins": MARGINS, "ui/CenterMessagePush": CENTER_PUSH}
        self.assertEqual(want, {n: self.syms[n]["rva"] for n in want})
        c = {n: self.consts[n]["value"] for n in self.consts if n.startswith(("ui/xp.", "ui/center."))}
        self.assertEqual({"ui/xp.frameObj": 0x40, "ui/xp.textObj": 0x20, "ui/xp.labelStyle": 0x10BBC, "ui/xp.textShown": 0x5D,
                          "ui/xp.smallSize": 0x10B9C, "ui/xp.textNode": 0x28, "ui/xp.textFlags": 0xB0, "ui/xp.textSize": 0x9C,
                          "ui/center.ring": 0x309B8, "ui/center.head": 0x580, "ui/center.tail": 0x588, "ui/center.capacity": 16,
                          "ui/center.entryBytes": 0x58, "ui/center.doorType": 9, "ui/center.doorSound": 0x12310,
                          "ui/center.new": 4, "ui/center.main": 8, "ui/center.second": 0x20, "ui/center.sound": 0x40}, c)
        # the text object's fields the way kiln.ui.values' tooltip recipe has them (ui/tt.*: shown +0x3d, node +8,
        # flags +0x90, size +0x7c) and the same font size
        self.assertEqual((0x3D, 0x08, 0x90, 0x7C), (c["ui/xp.textShown"] - 0x20, c["ui/xp.textNode"] - 0x20,
                                                    c["ui/xp.textFlags"] - 0x20, c["ui/xp.textSize"] - 0x20))
        self.assertEqual(self.consts["ui/tt.smallSize"]["value"], c["ui/xp.smallSize"])

    def test_every_pattern_of_the_fragment_matches_exactly_once(self):
        doc = json.loads(FRAGMENT.read_text())
        for name, d in doc["symbols"].items():
            for i, f in enumerate(d["find"]):
                lo, hi = self.resolver.text_lo, self.resolver.text_hi
                if "scope" in f:
                    lo = self.syms[f["scope"]["symbol"]]["rva"]
                    hi = lo + f["scope"]["size"]
                hits = self.resolver.scan(parse(f["pattern"])[0], lo, hi, limit=3)
                self.assertEqual(1, len(hits), f"{name}.find[{i}]")
                if "scope" in f:  # also once in the whole code: a site that cannot be mistaken
                    self.assertEqual(1, len(self.resolver.scan(parse(f["pattern"])[0], self.resolver.text_lo,
                                                               self.resolver.text_hi, limit=3)), f"{name}.find[{i}] in .text")

    def test_the_anchors_have_one_code_reference_each_inside_the_window_and_the_line(self):
        names = {b"LootLog\0": 0xC23EDA, b"lootLogRoot\0": 0xC23F2E, b"xpEntry\0": 0xCF9DF2, b"%s %+d\0": 0xCFA088}
        for text, ins in names.items():
            s = self.lea_target(ins)
            self.assertEqual(text, self.at(s, len(text)), text)
            self.assertEqual([ins], self.references(s), text)
        self.assertTrue(LOOT_LOG < 0xC23EDA < UPDATE_CALL < DRAW_CALL)
        self.assertTrue(XP_DRAW < 0xCF9DF2 < 0xCFA088 < XP_DRAW + 0x47C)

    def test_the_update_answer_opens_the_column_and_gates_the_games_draw(self):
        self.assertEqual(XP_UPDATE, self.target(UPDATE_CALL))
        self.assertEqual(bytes.fromhex("49 8b cf"), self.at(UPDATE_CALL - 3, 3))  # rcx = r15 = the line state
        self.assertEqual(bytes.fromhex("88 85 d0 00 00 00"), self.at(0xC2410B, 6))  # [rbp+0xd0] = al
        self.assertEqual(bytes.fromhex("0f b6 9d d0 00 00 00"), self.at(0xC2431A, 7))  # ebx = [rbp+0xd0]
        # no loot rows, no skill points and a false answer: the column is skipped (0xc24717)
        self.assertEqual(bytes.fromhex("84 db 0f 84"), self.at(0xC24332, 4))
        self.assertEqual(bytes.fromhex("84 db 74 08 49 8b cf"), self.at(DRAW_CALL - 7, 7))
        self.assertEqual(XP_DRAW, self.target(DRAW_CALL))
        # both mid hooks replace exactly one 5-byte call: the window's code decodes to an instruction at each site and
        # right after it, and none of its branches lands inside either call
        try:
            import capstone
        except ImportError:
            self.skipTest("capstone is not installed: the branch check needs a decoder")
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        end = 0xC24760  # the window's last ret is at 0xc2475e
        starts, targets = set(), []
        for ins in md.disasm(self.at(LOOT_LOG, end - LOOT_LOG), LOOT_LOG):
            starts.add(ins.address)
            if ins.mnemonic.startswith("j") and ins.op_str.startswith("0x"):
                targets.append((ins.address, int(ins.op_str, 16)))
        for site in (UPDATE_CALL, DRAW_CALL):
            self.assertIn(site, starts)
            self.assertIn(site + 5, starts)
            for at, t in targets:
                self.assertFalse(site < t < site + 5, f"a branch at {at:#x} lands inside {site:#x}")

    def test_the_label_recipe_calls_the_games_text_functions(self):
        label = 0xCF9F11
        self.assertEqual(CHILD_FRAME, self.target(label + 7))
        self.assertEqual(NATIVE_TEXT_LINE, self.target(0xCF9F49))
        self.assertEqual(NATIVE_TEXT_LINE, self.syms["ui/NativeTextLine"]["rva"])
        self.assertEqual(MARGINS_FN, self.target(0xCF9F8E))
        self.assertEqual(PLATE, self.target(0xCF9F98))
        self.assertEqual(NATIVE_TEXT_DRAW, self.target(0xCF9FA1))
        self.assertEqual(NATIVE_TEXT_DRAW, self.syms["ui/NativeTextDraw"]["rva"])
        self.assertEqual(FRAME_END, self.target(0xCF9FAB))
        self.assertEqual(FRAME_END, self.syms["ui/UiFrameEnd"]["rva"])
        self.assertEqual(bytes.fromhex("33 d2"), self.at(label, 2))  # the child frame's id: 0
        self.assertEqual(bytes.fromhex("45 33 c9"), self.at(0xCF9F29, 3))  # NativeTextLine mode 0
        # the margins setter copies 16 bytes to node + 0x98; the label's are {3, 0, 0, 0}
        self.assertEqual(bytes.fromhex("0f 10 02 0f 11 81 98 00 00 00 c3"), self.at(MARGINS_FN, 11))
        self.assertEqual(struct.pack("<4f", 3.0, 0, 0, 0), self.at(MARGINS, 16))
        # the child frame fills a 0x28-byte frame object (+0x22 its last byte), UiFrameEnd reads it back
        self.assertEqual(bytes.fromhex("c6 43 22 00"), self.at(CHILD_FRAME + 0x4E, 4))

    def test_nested_text_frame_during_construction(self):
        # A fault in text setup can leave this inner child open. The Win64 fault handler
        # uses this constructor interval and the game's flags to unwind it before the row.
        self.assertEqual(CHILD_FRAME, self.target(NATIVE_TEXT_LINE + 0x24))
        self.assertEqual(bytes.fromhex("c6 43 14 01"), self.at(CHILD_FRAME + 0x36, 4))  # owns layout stack entry
        self.assertEqual(0xD604E0, self.target(NATIVE_TEXT_LINE + 0x175))  # style and text setup
        self.assertEqual(bytes.fromhex("41 80 7e 16 00"), self.at(NATIVE_TEXT_LINE + 0x17A, 5))  # begin cleanup
        self.assertEqual(bytes.fromhex("41 c6 46 16 01"), self.at(NATIVE_TEXT_LINE + 0x1A1, 5))  # closed

    def test_the_centre_ring_and_the_door_message(self):
        # a full ring logs and drops the message
        logged = self.lea_target(0xD92C16)
        self.assertEqual(b"[game_ui] Center Message queue full", self.at(logged, 35))
        self.assertEqual(CENTER_PUSH, self.syms["ui/CenterMessagePush"]["rva"])
        # the entry is copied whole (0x58 bytes: 5 x 16 + 8): the text pointers are kept until the message is popped
        self.assertEqual(bytes.fromhex("f2 0f 10 49 50 f2 0f 11 4a 50"), self.at(0xD92BD0, 10))
        # doCenterMessage takes the entry at the tail and draws it by its type; type 9 goes to drawCelebratoryMessage
        self.assertEqual(bytes.fromhex("8b 86 88 05 00 00 83 e0 0f 48 6b c8 58"), self.at(0xB6E8D0, 13))
        slot = struct.unpack_from("<I", self.image.img, 0xB6E9C8 + 9 * 4)[0]
        self.assertEqual(CELEBRATORY, self.target(slot))
        self.assertTrue(CENTER_MESSAGES < slot < CENTER_MESSAGES + 0x860)
        # its type 9 path takes the main text (+8, +0x18 hash) and skips the level badge and number of types 0 and 1
        self.assertEqual(bytes.fromhex("83 e9 08 74 15"), self.at(0xCFDDA2, 5))
        self.assertEqual(bytes.fromhex("41 0f 10 44 24 08"), self.at(0xCFEB64, 6))
        self.assertEqual(bytes.fromhex("40 38 b5 f0 03 00 00 0f 84"), self.at(0xCFEC20, 9))  # badge only when [rbp+0x3f0]
        # the entry's fields kiln.ui.hudline writes are the drawers' own reads (since 0.2.0-dev.32.16): new +4 and the
        # sound +0x40 in drawCelebratoryMessage, its main text +8 (above), the second text +0x20 in the other drawer
        self.assertEqual(bytes.fromhex("41 38 74 24 04"), self.at(CELEBRATORY + 0xDE, 5))
        self.assertEqual(bytes.fromhex("41 0f 10 44 24 40"), self.at(CELEBRATORY + 0x191, 6))
        self.assertEqual(bytes.fromhex("41 0f 10 45 20"), self.at(0xCFFA74, 5))
        for name in ("@ui/CenterDrawNew", "@ui/CenterDrawSound", "@ui/CenterDrawMain", "@ui/CenterDrawSecond"):
            self.assertTrue(self.syms[name]["ok"], name)
        # the door message the banner copies: its push passes pauseLoot 0
        self.assertEqual(bytes.fromhex("33 d2"), self.at(0xB357A9, 2))
        self.assertEqual(CENTER_PUSH, self.target(0xB35807))


    def test_a_lost_drawer_probe_holds_only_the_banner(self):
        """Each drawer probe carries one of the entry's fields: a build where it does not match holds ui.hud.banner and
        no other feature (ui.hud.lines draws without the centre ring)."""
        for name, const in (("@ui/CenterDrawNew", "ui/center.new"), ("@ui/CenterDrawSound", "ui/center.sound"),
                            ("@ui/CenterDrawMain", "ui/center.main"), ("@ui/CenterDrawSecond", "ui/center.second")):
            with self.subTest(probe=name):
                doc = copy.deepcopy(self.doc)
                doc["symbols"][name]["find"] = [{"pattern": "DE AD BE EF 11 22 33 44 55 66 77 88"}]
                _, consts, features = Resolver(self.image, doc).run()
                self.assertFalse(consts.get(const, {}).get("ok"))  # a capture of no match is not there
                self.assertEqual({BANNER}, {n for n in self.features if self.features[n] != features.get(n)})


class XpLineServer(unittest.TestCase):
    """The dedicated server has no HUD: none of the fragment's patterns is in its code."""

    def test_no_pattern_matches_the_server(self):
        exe = os.environ.get(SERVER_ENV)
        if not exe:
            self.skipTest(f"set {SERVER_ENV} to a read-only copy of enshrouded_server.exe 26430253")
        image = Image(Path(exe))
        resolver = Resolver(image, merged(ROOT / "sigdb/symbols/server.json"))
        doc = json.loads(FRAGMENT.read_text())
        for name, d in doc["symbols"].items():
            for i, f in enumerate(d["find"]):
                hits = resolver.scan(parse(f["pattern"])[0], resolver.text_lo, resolver.text_hi, limit=1)
                self.assertEqual([], hits, f"{name}.find[{i}] on the server")


if __name__ == "__main__":
    unittest.main()

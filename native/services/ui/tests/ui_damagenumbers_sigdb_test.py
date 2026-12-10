#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Statically qualify kiln.ui.damagenumbers (sigdb feature ui.damage_numbers) on read-only client PE copies.

    python3 -I native/services/ui/tests/ui_damagenumbers_sigdb_test.py [--client <client.exe>]...

Without --client: checks sigdb feature/symbol/constant/site-contract completeness and the C ABI header
(no hardcoded game offsets). With --client: resolves ui.damage_numbers, checks hook windows (whole instructions >= 5
bytes, zero branches landing inside overwritten bytes), verifies the value formatter literal ('%u'), verifies
animation phase timings, and cross-checks kiln.types keen::ecs::HitEvent against ui/dmg.entry_id.
"""
import argparse
import hashlib
import json
import re
import struct
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))

from capstone import CS_ARCH_X86, CS_MODE_64, CS_GRP_CALL, CS_GRP_JUMP, Cs  # noqa: E402
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_REG_RIP  # noqa: E402
from defs import Tree  # noqa: E402
from peimg import Image  # noqa: E402
from sigdb_check import Resolver  # noqa: E402

FEATURE = "ui.damage_numbers"
SITES = (
    "ui/DmgNumberAfterAnim",
    "ui/DmgValAfterFormat",
    "ui/DmgValAfterTextLine",
    "ui/DmgImmuneTextCall",
    "ui/DmgImmuneDrawCall",
    "ui/DmgBeforeLabelStamps",
    "ui/DmgLabelTextCall",
    "ui/DmgLabelDrawCall",
)
PROBES = (
    "@ui/DmgCallDraw",
    "@ui/DmgDrawParentPos",
    "@ui/DmgDrawAnimSetup",
    "@ui/DmgCallAnimEval",
    "@ui/DmgAnimDurations",
    "@ui/DmgAnimScale",
    "@ui/DmgAnimAlpha",
    "@ui/DmgAnimAlphaImmune",
    "@ui/DmgCallDrawValue",
    "@ui/DmgCallLabels",
    "@ui/DmgLabelTarget",
    "@ui/DmgInstHealthbar",
    "@ui/DmgInstLabels",
)
CLIENTS = []


def tree():
    return Tree(ROOT / "sigdb" / "symbols" / "client.json")


class Definitions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.doc = tree().doc

    def test_feature_complete(self):
        feat = self.doc["features"][FEATURE]
        syms = set(feat["symbols"])
        consts = set(feat["constants"])
        for s in SITES + PROBES + ("ui/GameUiFrame", "ui/DoAllDamagePoints", "ui/DrawDamageNumber", "ui/DmgAnimEval",
                                 "ui/DrawDamageNumberValue", "ui/DrawDamageLabels", "ui/UiApp", "ui/NativeTextLine",
                                 "ui/NativeTextDraw"):
            self.assertIn(s, syms)
        sites = json.loads(
            (ROOT / "sigdb/symbols/client.d/sites-ui-core-client.json").read_text(encoding="utf-8")
        )["sites"]
        for s in SITES:
            self.assertIn(s, sites, f"missing site contract for {s}")
        for c in feat["constants"]:
            self.assertIn(c, self.doc["constants"], f"missing constant {c}")
        self.assertGreaterEqual(len(consts), 20)

    def test_header_has_no_game_offsets(self):
        header = (ROOT / "native/core/abi/services/kiln_ui_damagenumbers.h").read_text(encoding="utf-8")
        self.assertIn("KILN_UI_DAMAGENUMBERS_SERVICE", header)
        self.assertFalse(re.findall(r"0x[0-9a-fA-F]{4,}", header))

    def test_no_fallback_rvas(self):
        for name, d in self.doc["symbols"].items():
            if name.startswith(("ui/Dmg", "@ui/Dmg", "ui/DoAllDamagePoints")):
                for spec in d["find"]:
                    self.assertIn("pattern", spec, name)
                    self.assertNotIn("rva", spec, name)


def client_case(path):
    class ClientDamageNumbers(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.path = Path(path)
            cls.sha = hashlib.sha256(cls.path.read_bytes()).hexdigest()
            cls.image = Image(cls.path)
            cls.doc = tree().doc
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()
            cls.cs = Cs(CS_ARCH_X86, CS_MODE_64)
            cls.cs.detail = True

        def rva(self, name):
            r = self.symbols.get(name, {})
            self.assertTrue(r.get("ok"), f"{name}: {r.get('error')}")
            return r["rva"]

        def const(self, name):
            r = self.constants.get(name, {})
            self.assertTrue(r.get("ok"), f"{name}: {r}")
            return r["value"]

        def branch_targets(self, lo, hi):
            out = set()
            for i in self.cs.disasm(bytes(self.image.img[lo:hi]), lo):
                if (i.group(CS_GRP_JUMP) or i.group(CS_GRP_CALL)) and i.operands and i.operands[0].type == X86_OP_IMM:
                    out.add(i.operands[0].imm)
            return out

        def assert_hook_window(self, name, at, func_lo, func_hi, min_bytes=5, allow_rel_call_or_jcc=True):
            covered, end = [], at
            for i in self.cs.disasm(bytes(self.image.img[at:at + 32]), at):
                if end - at >= min_bytes:
                    break
                covered.append(i)
                end = i.address + i.size
            self.assertGreaterEqual(end - at, min_bytes, name)
            for i in covered:
                if i.group(CS_GRP_CALL):
                    self.assertTrue(allow_rel_call_or_jcc and i.operands and i.operands[0].type == X86_OP_IMM,
                                    f"{name}: non-rel32 call {i.mnemonic} {i.op_str}")
                elif i.group(CS_GRP_JUMP):
                    self.assertTrue(allow_rel_call_or_jcc and i.operands and i.operands[0].type == X86_OP_IMM and i.size >= 5,
                                    f"{name}: unsafe jump {i.mnemonic} {i.op_str} (size {i.size})")
                else:
                    for op in i.operands:
                        self.assertFalse(op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP,
                                         f"{name}: rip-relative {i.mnemonic} {i.op_str}")
            inside = {t for t in self.branch_targets(func_lo, func_hi) if at < t < end}
            self.assertEqual(inside, set(), f"{name}: branch lands inside hooked bytes {[hex(t) for t in inside]}")

        def test_feature_resolves(self):
            self.assertTrue(self.features.get(FEATURE), "ui.damage_numbers did not resolve")
            for c in self.doc["features"][FEATURE]["constants"]:
                self.const(c)

        def test_hook_windows_are_safe(self):
            do_all = self.rva("ui/DoAllDamagePoints")
            self.assert_hook_window("ui/DoAllDamagePoints", do_all, do_all, do_all + 5376, min_bytes=14, allow_rel_call_or_jcc=False)
            game_frame = self.rva("ui/GameUiFrame")
            self.assert_hook_window("ui/GameUiFrame", game_frame, game_frame, game_frame + 128, min_bytes=14, allow_rel_call_or_jcc=False)
            draw_value = self.rva("ui/DrawDamageNumberValue")
            self.assert_hook_window("ui/DrawDamageNumberValue", draw_value, draw_value, draw_value + 1024, min_bytes=14, allow_rel_call_or_jcc=False)
            draw_labels = self.rva("ui/DrawDamageLabels")
            self.assert_hook_window("ui/DrawDamageLabels", draw_labels, draw_labels, draw_labels + 1152, min_bytes=14, allow_rel_call_or_jcc=False)
            for name in SITES:
                at = self.rva(name)
                scope = next(s["scope"] for s in self.doc["symbols"][name]["find"] if "scope" in s)
                lo = self.rva(scope["symbol"])
                hi = lo + scope["size"]
                self.assertTrue(lo <= at < hi, name)
                self.assert_hook_window(name, at, lo, hi, min_bytes=5, allow_rel_call_or_jcc=True)

        def test_label_offsets_consistent(self):
            self.assertEqual(self.const("ui/dmg.inst_labels_slot1"), 8)
            self.assertGreater(self.const("ui/dmg.target_labels"), 0)
            self.assertGreater(self.const("ui/dmg.inst_healthbar"), 0)
            self.assertGreater(self.const("ui/dmg.setting_labels"), 0)
            self.assertEqual(self.const("ui/dmg.lbl_text_obj"), self.const("ui/footer.text"))
            self.assertGreater(self.const("ui/dmg.lbl_view"), 0)
            fnv_raw = self.const("ui/dmg.lbl_fnv")
            fnv_signed = fnv_raw - 256 if fnv_raw >= 128 else fnv_raw
            self.assertGreater(fnv_signed, -256)
            self.assertLess(fnv_signed, 256)

        def test_value_format_string_is_unsigned_decimal(self):
            at = self.rva("ui/DmgValAfterFormat")
            # Directly before ui/DmgValAfterFormat: lea r8, [rip + disp32] ("'%u'"), call FormatString
            insns = list(self.cs.disasm(bytes(self.image.img[at - 16:at]), at - 16))
            lea_r8 = [i for i in insns if i.mnemonic == "lea" and i.operands and i.operands[1].type == X86_OP_MEM and i.operands[1].mem.base == X86_REG_RIP]
            self.assertTrue(lea_r8, "expected RIP-relative format string load before ui/DmgValAfterFormat")
            str_rva = lea_r8[-1].address + lea_r8[-1].size + lea_r8[-1].operands[1].mem.disp
            raw = bytes(self.image.img[str_rva:str_rva + 4])
            self.assertEqual(raw[:3], b"%u\x00", f"unexpected format literal {raw!r}")

        def test_animation_durations_and_hitevents_match_types(self):
            imm_total = 2 * self.const("ui/dmg.imm_p1_ns") + self.const("ui/dmg.imm_p2_ns")
            norm_total = self.const("ui/dmg.norm_p1_ns") + self.const("ui/dmg.norm_p2_ns") + self.const("ui/dmg.norm_p3_ns")
            self.assertGreater(imm_total, 100_000_000)
            self.assertGreater(norm_total, 200_000_000)
            self.assertEqual(imm_total, 650_000_000)
            self.assertEqual(norm_total, 1_100_000_000)

            types_path = ROOT / "sigdb" / "types" / "client" / f"{self.sha}.json"
            if types_path.is_file():
                tdoc = json.loads(types_path.read_text(encoding="utf-8"))
                by_name = {t["name"]: t for t in tdoc.get("types", []) if isinstance(t, dict) and "qualifiedName" in t}
                by_qname = {t["qualifiedName"]: t for t in tdoc.get("types", []) if isinstance(t, dict) and "qualifiedName" in t}
                hit = by_qname["keen::ecs::HitEvent"]
                base = by_qname["keen::ecs::BaseHitEvent"]
                self.assertEqual(hit["size"], self.const("ui/dmg.entry_id"))
                base_fields = {f["name"] for f in base["fields"]}
                hit_fields = {f["name"] for f in hit["fields"]}
                self.assertTrue({"position", "rootSourceId", "targetId", "flags"} <= base_fields)
                self.assertTrue({"rootTargetId", "sourceId", "healthChange", "impactId",
                                 "weaponCategory", "damageTypes", "attackCategory", "hitReaction"} <= hit_fields)
                _ = by_name

    ClientDamageNumbers.__name__ = f"ClientDamageNumbers_{Path(path).parent.name}"
    return ClientDamageNumbers


def load_tests(loader, standard, pattern):
    suite = unittest.TestSuite([loader.loadTestsFromTestCase(Definitions)])
    for c in CLIENTS:
        suite.addTests(loader.loadTestsFromTestCase(client_case(c)))
    return suite


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--client", action="append", default=[], help="a read-only client enshrouded.exe path")
    args, rest = ap.parse_known_args()
    CLIENTS.extend(args.client)
    unittest.main(argv=[sys.argv[0]] + rest, verbosity=2)

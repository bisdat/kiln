#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Statically qualify kiln.ui.enemybars (sigdb feature ui.enemy_bars) on read-only PE copies.

    python3 -I native/services/ui/tests/ui_enemybars_sigdb_test.py [--client <client.exe>]... [--fptool <kiln-fptool>]

Without --client only the sigdb definitions and native ABI/source literal hygiene are checked. With --client, every
symbol and constant in ui.enemy_bars must resolve, hook prologues/mid-hooks must be clean whole instructions free of
incoming branch targets, every constant must sit in sane bounds, and the ui/EnemyBarGate site contract in
sites-ui-core-client.json must match when kiln-fptool is provided (or auto-discovered in $KILN_OUT).
"""
import argparse
import json
import os
from pathlib import Path
import re
import sys
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))

from capstone import CS_ARCH_X86, CS_MODE_64, CS_GRP_JUMP, Cs  # noqa: E402
from capstone.x86 import X86_OP_IMM  # noqa: E402
from defs import Tree  # noqa: E402
from peimg import Image  # noqa: E402
from sigdb_check import Resolver, check_sites  # noqa: E402

FEATURE = "ui.enemy_bars"
REQUIRED_SYMBOLS = (
    "ui/DoCachedHealthWidgets",
    "ui/EnemyBarGate",
    "ui/DrawCachedHealthWidget",
    "ui/ComputeWidgetAlpha",
    "ui/GameUiFrame",
    "ui/UiApp",
)
REQUIRED_CONSTANTS = (
    "ui/eb.cache_count",
    "ui/eb.setting_friendly",
    "ui/eb.setting_hostile",
    "ui/eb.draw_bias",
    "ui/eb.w_entity",
    "ui/eb.w_kind",
    "ui/eb.w_health",
    "ui/eb.w_max_health",
    "ui/eb.w_smooth_hp",
    "ui/eb.w_level",
    "ui/eb.w_vis_mode",
    "ui/eb.w_has_status",
    "ui/eb.w_fade_ts",
    "ui/eb.w_fade",
    "ui/eb.w_scale",
    "ui/eb.w_canvas_primary",
    "ui/eb.w_canvas_clamped",
    "ui/eb.w_use_clamped",
    "ui/eb.w_keep_vis",
    "ui/eb.w_expired",
    "ui/eb.w_keep_alive",
    "ui/eb.ui_game_data",
    "ui/eb.hud_valid",
    "ui/eb.hud_settings",
    "ui/eb.hud_scale",
    "ui/sys.frame_arg",
    "ui/sys.viewport",
    "ui/sys.px_per_unit",
    "ui/sys.canvas_w",
    "ui/sys.canvas_h",
)

CLIENTS = []
FPTOOL = None


def tree():
    return Tree(ROOT / "sigdb" / "symbols" / "client.json")


def find_fptool():
    if FPTOOL:
        return FPTOOL
    out = os.environ.get("KILN_OUT")
    if out:
        cand = Path(out) / "core-tests" / "kiln-fptool"
        if cand.is_file():
            return str(cand)
    return None


def _signed32(v):
    v &= 0xFFFFFFFF
    return v - 0x100000000 if v >= 0x80000000 else v


class Definitions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.doc = tree().doc
        cls.eb_doc = json.loads((ROOT / "sigdb/symbols/client.d/ui-enemy-bars.json").read_text(encoding="utf-8"))
        cls.sites_doc = json.loads(
            (ROOT / "sigdb/symbols/client.d/sites-ui-core-client.json").read_text(encoding="utf-8")
        )

    def test_feature_complete(self):
        self.assertIn(FEATURE, self.doc["features"])
        feat = self.doc["features"][FEATURE]
        syms = set(feat.get("symbols", []))
        consts = set(feat.get("constants", []))
        self.assertLessEqual(set(REQUIRED_SYMBOLS), syms)
        self.assertLessEqual(set(REQUIRED_CONSTANTS), consts)
        for name in self.eb_doc.get("symbols", {}):
            self.assertIn(name, syms)
        for name in self.eb_doc.get("constants", {}):
            self.assertIn(name, consts)

    def test_no_fallback_addresses(self):
        for name, defn in self.eb_doc.get("symbols", {}).items():
            for spec in defn.get("find", []):
                self.assertIn("pattern", spec, name)
                self.assertNotIn("rva", spec, name)

    def test_enemy_bar_gate_site_contract(self):
        sites = self.sites_doc.get("sites", {})
        self.assertIn("ui/EnemyBarGate", sites)
        gate = sites["ui/EnemyBarGate"]
        self.assertEqual(set(gate.get("reads", {}).keys()), {"rax", "rbx"})
        self.assertEqual(set(gate.get("writes", {}).keys()), {"rax"})

    def test_no_hardcoded_game_hex_offsets(self):
        rx = re.compile(r"\b0x[0-9a-fA-F]{4,}\b")
        for rel in (
            "native/core/abi/services/kiln_ui_enemybars.h",
            "native/core/src/services/ui_native_enemybars.cpp",
        ):
            text = (ROOT / rel).read_text(encoding="utf-8")
            self.assertEqual(rx.findall(text), [], f"{rel} must not hardcode 4+ digit hex offsets")


def client_case(path):
    class ClientEnemyBars(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.img = Image(str(path))
            cls.doc = tree().doc
            cls.res = Resolver(cls.img, cls.doc)
            cls.syms, cls.consts, cls.feats = cls.res.run()

        def test_feature_and_constants_resolve(self):
            self.assertTrue(self.feats.get(FEATURE), f"{path}: feature {FEATURE} off")
            for sym in REQUIRED_SYMBOLS:
                self.assertTrue(self.syms.get(sym, {}).get("ok"), f"{path}: missing {sym}")
            for cst in REQUIRED_CONSTANTS:
                self.assertTrue(self.consts.get(cst, {}).get("ok"), f"{path}: missing {cst}")

            v = {k: self.consts[k]["value"] for k in REQUIRED_CONSTANTS}
            self.assertTrue(0 < v["ui/eb.cache_count"] < 0x20000, f"cache_count={hex(v['ui/eb.cache_count'])}")
            self.assertTrue(0x1000 <= v["ui/eb.setting_friendly"] <= 0x80000)
            self.assertTrue(0x1000 <= v["ui/eb.setting_hostile"] <= 0x80000)
            self.assertTrue(0 < abs(v["ui/eb.setting_friendly"] - v["ui/eb.setting_hostile"]) <= 8)

            bias = _signed32(v["ui/eb.draw_bias"])
            self.assertTrue(-4096 <= bias < 0, f"unexpected draw_bias={bias}")

            for wk in (
                "ui/eb.w_entity",
                "ui/eb.w_kind",
                "ui/eb.w_health",
                "ui/eb.w_max_health",
                "ui/eb.w_smooth_hp",
                "ui/eb.w_level",
                "ui/eb.w_vis_mode",
                "ui/eb.w_has_status",
                "ui/eb.w_fade_ts",
                "ui/eb.w_fade",
                "ui/eb.w_scale",
                "ui/eb.w_canvas_primary",
                "ui/eb.w_canvas_clamped",
                "ui/eb.w_use_clamped",
                "ui/eb.w_keep_vis",
                "ui/eb.w_expired",
                "ui/eb.w_keep_alive",
            ):
                if wk == "ui/eb.w_entity":
                    self.assertTrue(0 <= v[wk] <= 0x300, wk)
                else:
                    self.assertTrue(0 < v[wk] <= 0x300, wk)

            self.assertTrue(0 <= v["ui/eb.ui_game_data"] <= 0x1000)
            self.assertTrue(0 < v["ui/eb.hud_valid"] <= 0x80000)
            self.assertTrue(0 < v["ui/eb.hud_settings"] <= 0x80000)
            self.assertTrue(0 <= v["ui/eb.hud_scale"] <= 4096)
            self.assertTrue(0 < v["ui/sys.frame_arg"] <= 4096)

        def test_hook_sites_safe(self):
            md = Cs(CS_ARCH_X86, CS_MODE_64)
            md.detail = True

            # Entry raw hook: ui/DoCachedHealthWidgets needs >= 5 clean prologue bytes.
            fn_rva = self.syms["ui/DoCachedHealthWidgets"]["rva"]
            fn_code = self.img.img[fn_rva : fn_rva + 1280]
            insns = list(md.disasm(fn_code, fn_rva))
            self.assertTrue(insns, "failed to disassemble ui/DoCachedHealthWidgets")
            covered = 0
            for ins in insns:
                covered += ins.size
                if covered >= 5:
                    break
            self.assertGreaterEqual(covered, 5)

            # Mid-hook: ui/EnemyBarGate sits at `cmp byte ptr [rax], r12b; sete al` (6 bytes >= 5).
            gate_rva = self.syms["ui/EnemyBarGate"]["rva"]
            gate_bytes = self.img.img[gate_rva : gate_rva + 16]
            self.assertEqual(gate_bytes[:6], b"\x44\x38\x20\x0f\x94\xc0")
            gate_insns = list(md.disasm(gate_bytes, gate_rva))
            self.assertGreaterEqual(len(gate_insns), 2)
            self.assertEqual(gate_insns[0].size + gate_insns[1].size, 6)

            # No branch inside DoCachedHealthWidgets lands mid-instruction inside [gate_rva+1, gate_rva+6).
            branch_targets = set()
            for ins in insns:
                if ins.group(CS_GRP_JUMP) and ins.operands and ins.operands[0].type == X86_OP_IMM:
                    branch_targets.add(ins.operands[0].imm)
            interior = set(range(gate_rva + 1, gate_rva + 6))
            self.assertEqual(branch_targets & interior, set())

        def test_fptool_site_contract(self):
            fp = find_fptool()
            if not fp:
                self.skipTest("no kiln-fptool supplied (--fptool or $KILN_OUT/core-tests/kiln-fptool)")
            sites_doc = json.loads(
                (ROOT / "sigdb/symbols/client.d/sites-ui-core-client.json").read_text(encoding="utf-8")
            )
            site_doc = {"sites": {"ui/EnemyBarGate": sites_doc["sites"]["ui/EnemyBarGate"]}}
            results, bad = check_sites(site_doc, self.res, self.syms, self.consts, str(path), fp)
            self.assertEqual(bad, 0, results)
            self.assertEqual(results.get("ui/EnemyBarGate", {}).get("verdict"), "match", results)

    ClientEnemyBars.__name__ = f"ClientEnemyBars_{Path(path).parent.name}_{Path(path).stem[:12]}"
    return ClientEnemyBars


def load_tests(loader, tests, pattern):
    suite = unittest.TestSuite()
    suite.addTests(loader.loadTestsFromTestCase(Definitions))
    for c in CLIENTS:
        suite.addTests(loader.loadTestsFromTestCase(client_case(c)))
    return suite


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--client", action="append", default=[], help="path to read-only client enshrouded.exe")
    ap.add_argument("--fptool", help="path to kiln-fptool binary")
    args, rest = ap.parse_known_args()
    CLIENTS = args.client
    FPTOOL = args.fptool
    unittest.main(argv=[sys.argv[0]] + rest)

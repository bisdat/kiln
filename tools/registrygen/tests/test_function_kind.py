#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests of registrygen's function kind ("kind": "function", schema/registry/gameFunctions.json):
validation against sigdb/symbols/ and sigdb/types/, Win64 register & mode/tap rules, ids.lock.json storage under
"fields" (launcher report.ts compatible), generated native schema (gate_functions_schema.g.h), C++20 typed bindings
(game_functions.g.h, compile- and behavior-tested with clang++), docs (gameFunctions.md), and regmap_check exclusion.

    python3 -I -m unittest tools/registrygen/tests/test_function_kind.py
"""
import copy
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE))

import registrygen as rg  # noqa: E402
import regmap_check  # noqa: E402
from test_registrygen import MINI, Tree  # noqa: E402


SERVER_SYMS = {
    "symbols": {
        "items/EquipItem": {"find": [{"pattern": "48 89 5C 24 08 E8 {items/Helper:rel32}"}]},
        "combat/ApplyDamage": {"find": [{"pattern": "48 89 5C 24 10"}]},
        "combat/DamageRaw": {"find": [{"pattern": "89 45 F0"}]},
        "combat/DamageMod": {"find": [{"pattern": "01 45 F0"}]},
        "combat/XmmGuid": {"find": [{"pattern": "0F 28 F0"}]},
        "combat/MemMutate": {"find": [{"pattern": "C7 45 F0 00 00 00 00"}]},
        "items/SretFunc": {"find": [{"pattern": "48 89 4C 24 08"}]},
        "server/OnlyFunc": {"find": [{"pattern": "48 83 EC 28"}]},
    },
    "constants": {},
    "features": {
        "items.equip": {"symbols": ["items/EquipItem"]},
    },
}

CLIENT_SYMS = {
    "symbols": {
        "ui/GameUiFrame": {"find": [{"pattern": "48 89 5C 24 08"}]},
        "preview/RecordFrame": {"find": [{"pattern": "40 55 56 57"}]},
        "preview/RecordHook": {"find": [{"pattern": "49 8B 06"}]},
        "ui/SlotTap": {"find": [{"pattern": "48 8B C1"}]},
    },
    "constants": {},
    "features": {},
}

SERVER_D_SHARED = {
    "symbols": {
        "shared/DroppedOnClient": {"find": [{"pattern": "90 90 90"}]},
        "shared/KeptOnClient": {"find": [{"pattern": "CC CC CC"}]},
    },
    "constants": {},
    "features": {},
}

CLIENT_D_OVERLAY = {
    "extends": "server.d/shared.json",
    "symbols": {
        "client/AddedInOverlay": {"find": [{"pattern": "C3"}]},
    },
    "remove": {
        "symbols": ["shared/DroppedOnClient"],
    },
}

TYPES_DUMP = {
    "schema": 2,
    "side": "server",
    "exe_sha256": "0" * 64,
    "components": [],
    "events": [],
    "types": [
        {
            "name": "EquipmentSlot",
            "qualifiedName": "keen::EquipmentSlot",
            "kind": 12,
            "size": 1,
            "align": 1,
            "inner": "keen::uint8",
            "values": [{"name": "Armour_Head", "value": 5}],
        },
        {
            "name": "Result12",
            "qualifiedName": "keen::Result12",
            "kind": 18,
            "size": 12,
            "align": 4,
            "fields": [],
        },
    ],
}

SAMPLE = {
    "$schema": "../registry-function.schema.json",
    "registrySchema": 1,
    "registry": "gameFunctions",
    "typeName": "GameFunctions",
    "version": "0.1.0",
    "stability": "experimental",
    "experimentalId": "KILNX035",
    "kind": "function",
    "doc": "Canonical catalog of game functions and mid-function taps.",
    "entries": [
        {
            "id": "ui.gameUiFrame",
            "displayName": "UI Frame Update",
            "side": "client",
            "thread": "clientMain",
            "symbol": "ui/GameUiFrame",
            "callingConvention": "win64",
            "stability": "service",
            "modes": ["observe", "before", "after"],
            "capability": "ui.screens",
            "params": [
                {"name": "uiSystem", "type": "opaquePtr", "reg": "rcx"},
                {"name": "arg2", "type": "constOpaquePtr", "reg": "rdx", "mutable": False},
            ],
            "returns": "void",
            "taps": [
                {
                    "name": "slotLoaded",
                    "symbol": "ui/SlotTap",
                    "mode": "observe",
                    "capability": "ui.preview",
                    "reads": [{"name": "uiSlot", "reg": "rcx", "type": "opaquePtr"}],
                }
            ],
        },
        {
            "id": "ui.recordFrame",
            "displayName": "Record Frame",
            "side": "client",
            "thread": "render",
            "symbol": "preview/RecordFrame",
            "callingConvention": "win64",
            "stability": "internal",
            "modes": [],
            "capability": "ui.preview",
            "params": [{"name": "application", "type": "opaquePtr", "reg": "rcx"}],
            "returns": "void",
            "taps": [
                {
                    "name": "entry",
                    "symbol": "preview/RecordFrame",
                    "mode": "observe",
                    "reads": [{"name": "application", "reg": "rcx", "type": "opaquePtr"}],
                },
                {
                    "name": "recordHook",
                    "symbol": "preview/RecordHook",
                    "mode": "observe",
                    "reads": [
                        {"name": "optionsSlot", "reg": "r14", "type": "opaquePtr"},
                        {"name": "frameBase", "reg": "rbp", "type": "opaquePtr"},
                    ],
                },
            ],
        },
        {
            "id": "items.equipItem",
            "displayName": "Equip Item",
            "side": "both",
            "thread": "jobWorker",
            "symbol": "items/EquipItem",
            "callingConvention": "win64",
            "stability": "advanced",
            "modes": ["call", "observe", "before", "after", "cancel", "override"],
            "capability": "items.equip",
            "params": [
                {"name": "resultOut", "type": "sretPtr", "reg": "rcx"},
                {"name": "tx", "type": "opaquePtr", "reg": "rdx"},
                {"name": "fromSlot", "type": "slotId", "reg": "r8"},
                {"name": "equipSlot", "type": "enum:keen::EquipmentSlot", "reg": "r9b"},
            ],
            "returns": "opaquePtr",
        },
        {
            "id": "combat.applyDamage",
            "displayName": "Apply Damage",
            "side": "both",
            "thread": "jobWorker",
            "symbol": "combat/ApplyDamage",
            "callingConvention": "win64",
            "stability": "service",
            "modes": [],
            "capability": "combat.damage_calc",
            "params": [
                {"name": "resultOut", "type": "sretPtr", "reg": "rcx"},
                {"name": "args", "type": "opaquePtr", "reg": "rdx"},
                {"name": "ctx", "type": "opaquePtr", "reg": "r8"},
            ],
            "returns": "opaquePtr",
            "taps": [
                {
                    "name": "damageRaw",
                    "symbol": "combat/DamageRaw",
                    "mode": "observe",
                    "checked": True,
                    "reads": [
                        {"name": "rawSum", "reg": "eax", "type": "s32"},
                        {"name": "frameBase", "reg": "rbp", "type": "opaquePtr"},
                    ],
                },
                {
                    "name": "damageMod",
                    "symbol": "combat/DamageMod",
                    "mode": "modify",
                    "checked": True,
                    "reads": [
                        {"name": "damage", "reg": "eax", "type": "s32"},
                        {"name": "scale", "reg": "xmm1", "type": "f32"},
                    ],
                    "writes": [
                        {"name": "damage", "reg": "eax", "type": "s32"},
                        {"name": "scale", "reg": "xmm1", "type": "f32"},
                    ],
                },
                {
                    "name": "xmmGuid",
                    "symbol": "combat/XmmGuid",
                    "mode": "modify",
                    "reads": [
                        {"name": "guid", "reg": "xmm6", "type": "xmm128"},
                        {"name": "strView", "reg": "xmm7", "type": "xmm128"},
                    ],
                    "writes": [
                        {"name": "guid", "reg": "xmm6", "type": "xmm128"},
                    ],
                },
                {
                    "name": "memMutate",
                    "symbol": "combat/MemMutate",
                    "mode": "observe",
                    "mutatesMemory": True,
                    "reads": [
                        {"name": "frameBase", "reg": "rbp", "type": "opaquePtr"},
                    ],
                },
            ],
        },
        {
            "id": "items.sretCall",
            "displayName": "Sret Call",
            "side": "both",
            "thread": "any",
            "symbol": "items/SretFunc",
            "callingConvention": "win64",
            "stability": "service",
            "modes": ["call", "observe", "before", "after"],
            "sret": True,
            "returnSize": 12,
            "params": [
                {"name": "owner", "type": "opaquePtr", "reg": "rdx"},
                {"name": "a", "type": "u32", "reg": "r8d"},
                {"name": "b", "type": "f32", "reg": "xmm3"},
                {"name": "extra", "type": "u64", "reg": "stack0"},
            ],
            "returns": "struct:keen::Result12",
        },
    ],
}


def make_tree(schema=None, include_sigdb=True):
    t = Tree(MINI)
    t.write(schema if schema is not None else copy.deepcopy(SAMPLE), "gameFunctions")
    if include_sigdb:
        sym_dir = t.root / "sigdb" / "symbols"
        (sym_dir / "server.d").mkdir(parents=True)
        (sym_dir / "client.d").mkdir(parents=True)
        (sym_dir / "server.json").write_text(json.dumps(SERVER_SYMS), encoding="utf-8")
        # Client gets server.d shared files plus client.json and client.d overlays.
        # Put items/EquipItem + combat/* in server.d/combat.json so both sides inherit them!
        client_base = copy.deepcopy(CLIENT_SYMS)
        client_base["symbols"].update(SERVER_SYMS["symbols"])
        client_base["symbols"].pop("server/OnlyFunc")
        (sym_dir / "client.json").write_text(json.dumps(client_base), encoding="utf-8")
        (sym_dir / "server.d" / "shared.json").write_text(json.dumps(SERVER_D_SHARED), encoding="utf-8")
        (sym_dir / "client.d" / "shared.json").write_text(json.dumps(CLIENT_D_OVERLAY), encoding="utf-8")
        for side in ("server", "client"):
            td = t.root / "sigdb" / "types" / side
            td.mkdir(parents=True)
            dump = copy.deepcopy(TYPES_DUMP)
            dump["side"] = side
            (td / f"{'0' * 64}.json").write_text(json.dumps(dump), encoding="utf-8")
    return t


class FunctionKindTests(unittest.TestCase):
    def errors_of(self, schema, include_sigdb=True):
        t = make_tree(schema, include_sigdb=include_sigdb)
        try:
            return rg.load(t.root).errors
        finally:
            t.close()

    def test_valid_function_registry_loads(self):
        t = make_tree()
        try:
            m = rg.load(t.root)
            self.assertEqual(m.errors, [])
            reg = m.registries["gameFunctions"]
            self.assertTrue(reg.function)
            self.assertFalse(reg.instance)
            self.assertFalse(reg.assets)
            self.assertEqual(len(reg.rows), 5)
            self.assertEqual(rg.missing_guides(m), ["schema/registry/things.guide.md is missing: every registry page ends with the sections " + ", ".join(rg.GUIDE_SECTIONS)])
        finally:
            t.close()

    def test_sigdb_symbol_validation_and_overlays(self):
        def bad(change, needle):
            s = copy.deepcopy(SAMPLE)
            change(s)
            errs = self.errors_of(s)
            self.assertTrue(any(needle in e for e in errs), f"{needle!r} not in {errs}")

        # Missing symbol on client
        bad(lambda s: s["entries"][0].update(symbol="ui/DoesNotExist"), "ui/DoesNotExist")
        # Symbol present on server only, declared "both" -> missing on client
        bad(lambda s: s["entries"][2].update(symbol="server/OnlyFunc"), "client")
        # Symbol removed by client.d overlay -> fails on client
        bad(lambda s: s["entries"][0].update(symbol="shared/DroppedOnClient"), "shared/DroppedOnClient")
        # Tap symbol missing
        bad(lambda s: s["entries"][0]["taps"][0].update(symbol="ui/MissingTap"), "ui/MissingTap")

        # Valid: {name:rel32} capture accepted on both sides
        s = copy.deepcopy(SAMPLE)
        s["entries"].append({
            "id": "items.helper",
            "side": "both",
            "thread": "jobWorker",
            "symbol": "items/Helper",
            "callingConvention": "win64",
            "stability": "internal",
            "modes": ["observe"],
            "params": [],
            "returns": "void",
        })
        self.assertEqual(self.errors_of(s), [])

        # Valid: client.d added symbol and inherited server.d symbol both accepted
        s2 = copy.deepcopy(SAMPLE)
        s2["entries"].append({
            "id": "ui.overlayFn",
            "side": "client",
            "thread": "clientMain",
            "symbol": "client/AddedInOverlay",
            "callingConvention": "win64",
            "stability": "internal",
            "modes": ["observe"],
            "params": [],
            "returns": "void",
        })
        s2["entries"].append({
            "id": "ui.sharedFn",
            "side": "both",
            "thread": "any",
            "symbol": "shared/KeptOnClient",
            "callingConvention": "win64",
            "stability": "internal",
            "modes": ["observe"],
            "params": [],
            "returns": "void",
        })
        self.assertEqual(self.errors_of(s2), [])

    def test_reflected_type_validation(self):
        def bad(change, needle):
            s = copy.deepcopy(SAMPLE)
            change(s)
            errs = self.errors_of(s)
            self.assertTrue(any(needle in e for e in errs), f"{needle!r} not in {errs}")

        bad(lambda s: s["entries"][2]["params"][3].update(type="enum:keen::NoSuchEnum"), "keen::NoSuchEnum")
        bad(lambda s: s["entries"][2].update(returns="struct:keen::NoSuchStruct"), "keen::NoSuchStruct")
        bad(lambda s: s["entries"][0]["taps"][0]["reads"][0].update(type="ptr:keen::Ghost"), "keen::Ghost")
        bad(lambda s: s["entries"][0]["params"][0].update(type="void"), "void")
        bad(lambda s: s["entries"][0].update(returns="sretPtr"), "sretPtr")

    def test_modes_taps_and_win64_register_rules(self):
        def bad(change, needle):
            s = copy.deepcopy(SAMPLE)
            change(s)
            errs = self.errors_of(s)
            self.assertTrue(any(needle in e for e in errs), f"{needle!r} not in {errs}")

        # Top-level checks
        bad(lambda s: s.pop("entries"), '"entries" is missing')
        bad(lambda s: s.update(extraKey=1), 'unknown key "extraKey"')
        # Entry id format & duplicates
        bad(lambda s: s["entries"][0].update(id="noDotHere"), "id")
        bad(lambda s: s["entries"][1].update(id="ui.gameUiFrame"), "duplicate")
        # Duplicate (side, symbol): server entry colliding with "both" entry
        bad(lambda s: s["entries"].append({
            "id": "items.equipDup", "side": "server", "thread": "jobWorker", "symbol": "items/EquipItem",
            "callingConvention": "win64", "stability": "internal", "modes": ["observe"], "params": [], "returns": "void",
        }), "items/EquipItem")
        # Tap sharing parent symbol disallowed when parent has non-empty modes
        bad(lambda s: s["entries"][0]["taps"].append({
            "name": "badEntryTap", "symbol": "ui/GameUiFrame", "mode": "observe", "reads": [],
        }), "ui/GameUiFrame")
        # Duplicate tap name within function
        bad(lambda s: s["entries"][0]["taps"].append({
            "name": "slotLoaded", "symbol": "client/AddedInOverlay", "mode": "observe", "reads": [],
        }), "slotLoaded")
        # cancel without before
        bad(lambda s: s["entries"][2].update(modes=["call", "cancel"]), "before")
        # observe tap with writes
        bad(lambda s: s["entries"][0]["taps"][0].update(writes=[{"name": "x", "reg": "rax", "type": "u64"}]), "writes")
        # modify tap without writes
        bad(lambda s: s["entries"][3]["taps"][1].update(writes=[]), "writes")
        # modify tap writing rsp (read-only)
        bad(lambda s: s["entries"][3]["taps"][1].update(writes=[{"name": "sp", "reg": "rsp", "type": "opaquePtr"}]), "rsp")
        # Invalid register name
        bad(lambda s: s["entries"][0]["taps"][0]["reads"][0].update(reg="zmm99"), "zmm99")
        # Win64 param register position mismatch
        bad(lambda s: s["entries"][0]["params"][0].update(reg="rdx"), "rcx")
        bad(lambda s: s["entries"][0]["params"][0].update(type="f32", reg="rcx"), "xmm0")
        # 5th arg must be stack0
        bad(lambda s: s["entries"][2]["params"].append({"name": "fifth", "type": "u32", "reg": "r10"}), "stack0")
        # sret: true shifts param 0 to rdx (position 1)
        bad(lambda s: s["entries"][0].update(sret=True, returns="struct:keen::Result12", returnSize=12), "rdx")
        # sret: true with returns='void' refused
        bad(lambda s: s["entries"][4].update(returns="void"), "sret=true")
        # stackArgs < declared stack parameters refused
        bad(lambda s: s["entries"][4].update(stackArgs=0), "stackArgs")
        # Reserved event member names refused
        bad(lambda s: s["entries"][0]["params"][0].update(name="caller"), "reserved")
        bad(lambda s: s["entries"][0]["taps"][0]["reads"][0].update(name="caller"), "invalid binding name")
        # xmm128 refused on GPR and on function params/returns
        bad(lambda s: s["entries"][3]["taps"][2]["reads"][0].update(reg="rax"), "xmm0..xmm15")
        bad(lambda s: s["entries"][3]["taps"][2]["writes"][0].update(reg="rax"), "xmm0..xmm15")
        bad(lambda s: s["entries"][0]["params"][0].update(type="xmm128"), "xmm128")
        bad(lambda s: s["entries"][0].update(returns="xmm128"), "xmm128")
        # mutatesMemory must be boolean
        bad(lambda s: s["entries"][3]["taps"][3].update(mutatesMemory="yes"), "mutatesMemory")

        # Valid 5th arg in stack0 and float in xmm1
        s = copy.deepcopy(SAMPLE)
        s["entries"][2]["params"].append({"name": "fifth", "type": "u32", "reg": "stack0"})
        s["entries"][0]["params"][1] = {"name": "dt", "type": "f32", "reg": "xmm1"}
        self.assertEqual(self.errors_of(s), [])

    def test_ids_lock_and_stable_id_and_evolution(self):
        t = make_tree()
        try:
            lock = rg.update_lock(t.root)
            lr = lock["registries"]["gameFunctions"]
            self.assertEqual(lr["kind"], "function")
            # Stored under "fields" (launcher report.ts compatibility!)
            self.assertIn("fields", lr)
            self.assertNotIn("entries", lr)
            eq = lr["fields"]["items.equipItem"]
            self.assertEqual(eq["kind"], "function")
            self.assertEqual(eq["side"], "both")
            self.assertEqual(eq["stability"], "advanced")
            self.assertEqual(eq["symbol"], "items/EquipItem")
            self.assertEqual(eq["modes"], ["call", "observe", "before", "after", "cancel", "override"])
            self.assertEqual(lr["fields"]["combat.applyDamage"]["taps"], ["damageRaw", "damageMod", "xmmGuid", "memMutate"])

            # Matching explicit stableId passes
            expected_sid = (lr["id"] << 16) | eq["id"]
            s = copy.deepcopy(SAMPLE)
            s["entries"][2]["stableId"] = expected_sid
            t.write(s, "gameFunctions")
            self.assertEqual(rg.lock_errors(rg.load(t.root), lock), [])

            # Mismatched explicit stableId is refused
            s["entries"][2]["stableId"] = expected_sid + 1
            t.write(s, "gameFunctions")
            errs = rg.lock_errors(rg.load(t.root), lock)
            self.assertTrue(any("stableId" in e for e in errs), errs)

            # Removing a mode without breaking version bump is refused
            s = copy.deepcopy(SAMPLE)
            s["version"] = "0.1.1"
            s["entries"][2]["modes"] = ["call", "observe"]
            t.write(s, "gameFunctions")
            errs = rg.lock_errors(rg.load(t.root), lock)
            self.assertTrue(any("breaking change" in e for e in errs), errs)

            # Adding a mode with patch bump is additive (accepted by update_lock)
            s = copy.deepcopy(SAMPLE)
            s["version"] = "0.1.1"
            s["entries"][0]["modes"] = ["observe", "before", "after", "cancel"]
            t.write(s, "gameFunctions")
            lock2 = rg.update_lock(t.root)
            self.assertEqual(lock2["registries"]["gameFunctions"]["fields"]["ui.gameUiFrame"]["modes"],
                             ["observe", "before", "after", "cancel"])

            # Removing a locked entry without retirement is refused
            s = copy.deepcopy(SAMPLE)
            s["version"] = "0.1.2"
            s["entries"] = [e for e in s["entries"] if e["id"] != "combat.applyDamage"]
            t.write(s, "gameFunctions")
            errs = rg.lock_errors(rg.load(t.root), lock2)
            self.assertTrue(any("combat.applyDamage" in e and "removed without being retired" in e for e in errs), errs)
        finally:
            t.close()

    def test_outputs_and_cpp_compilation(self):
        t = make_tree()
        try:
            lock = rg.update_lock(t.root)
            m = rg.load(t.root)
            out = rg.render(m, lock)
            # Excluded from definitions & instance & assets outputs
            self.assertNotIn('"gameFunctions"', out[rg.NATIVE])
            self.assertNotIn("GameFunctions", out[f"{rg.CS_DIR}/RegistrySchema.gen.cs"])
            self.assertNotIn("GameFunctions", out[rg.SECTION])
            self.assertNotIn(f"{rg.CS_DIR}/GameFunctions.gen.cs", out)
            self.assertNotIn(rg.GATE_NATIVE, out)
            self.assertNotIn(rg.GATE_ASSETS_NATIVE, out)

            # Schema native header
            schema_h = out[rg.GATE_FUNCTIONS_NATIVE]
            self.assertIn("namespace kiln::gate::functions_schema", schema_h)
            self.assertIn("struct TapDesc", schema_h)
            self.assertIn("struct FuncDesc", schema_h)
            self.assertIn("kTaps_Ui_GameUiFrame", schema_h)
            self.assertIn("kTaps_Combat_ApplyDamage", schema_h)
            self.assertIn("kFunctions[]", schema_h)
            self.assertIn("kFunctionCount", schema_h)
            self.assertIn("KILN_GF_REG_RAX", schema_h)
            self.assertIn("KILN_GF_REG_XMM1", schema_h)

            # Docs page (no em dashes, documents mutatesMemory & per-area headers)
            doc_md = out[f"{rg.DOCS}/gameFunctions.md"]
            self.assertIn("# gameFunctions", doc_md)
            self.assertIn("items.equipItem", doc_md)
            self.assertIn("combat.applyDamage", doc_md)
            self.assertIn("observe (mutates memory)", doc_md)
            self.assertIn("native/core/abi/game_functions/<area>.g.h", doc_md)
            self.assertNotIn("\u2014", doc_md)

            # Per-area headers + common + umbrella + stale check!
            expected_headers = {
                rg.GATE_FUNCTIONS_ABI,
                rg.GATE_FUNCTIONS_ABI_COMMON,
                f"{rg.GATE_FUNCTIONS_ABI_DIR}/combat.g.h",
                f"{rg.GATE_FUNCTIONS_ABI_DIR}/items.g.h",
                f"{rg.GATE_FUNCTIONS_ABI_DIR}/ui.g.h",
            }
            for rel in expected_headers:
                self.assertIn(rel, out)
                self.assertNotIn("\u2014", out[rel])
                self.assertIn("gate: binder raw", out[rel])
            self.assertIn("gate: binder raw", schema_h)
            self.assertIn('#include "game_functions/common.g.h"', out[rg.GATE_FUNCTIONS_ABI])
            self.assertIn('#include "game_functions/combat.g.h"', out[rg.GATE_FUNCTIONS_ABI])
            self.assertIn('#include "game_functions/items.g.h"', out[rg.GATE_FUNCTIONS_ABI])
            self.assertIn('#include "game_functions/ui.g.h"', out[rg.GATE_FUNCTIONS_ABI])
            self.assertIn("read_xmm128", out[f"{rg.GATE_FUNCTIONS_ABI_DIR}/combat.g.h"])
            self.assertIn("write_xmm128", out[f"{rg.GATE_FUNCTIONS_ABI_DIR}/combat.g.h"])
            self.assertIn("kMutatesMemory = true", out[f"{rg.GATE_FUNCTIONS_ABI_DIR}/combat.g.h"])

            # Verify write_outputs + stale() catches orphan area headers under native/core/abi/game_functions/
            rg.write_outputs(t.root, out)
            self.assertEqual(rg.stale(t.root, out), [])
            orphan = t.root / rg.GATE_FUNCTIONS_ABI_DIR / "orphan.g.h"
            orphan.write_text("// stale\n", encoding="utf-8")
            self.assertTrue(any("orphan.g.h" in b for b in rg.stale(t.root, out)))
            rg.write_outputs(t.root, out)
            self.assertFalse(orphan.exists())
            self.assertEqual(rg.stale(t.root, out), [])

            # Verify Phase 5b C# codegen (GameFunctions.gen.cs): only advanced entries emitted, never internal/service!
            cs_rel = f"{rg.HOOKS_CS_DIR}/GameFunctions.gen.cs"
            self.assertIn(cs_rel, out)
            cs_text = out[cs_rel]
            self.assertNotIn("<auto-generated", cs_text)
            self.assertNotIn("\u2014", cs_text)
            self.assertIn("namespace Kiln;", cs_text)
            self.assertIn("public static partial class GameFunctions", cs_text)
            self.assertIn("public static class Items", cs_text)
            self.assertIn("public static readonly global::Kiln.GameFunctionDescriptor EquipItem = new(", cs_text)
            self.assertIn('"items.equipItem"', cs_text)
            # Internal and service entries MUST NEVER appear in GameFunctions.gen.cs
            self.assertNotIn("GameUiFrame", cs_text)
            self.assertNotIn("RecordFrame", cs_text)
            self.assertNotIn("ApplyDamage", cs_text)
            self.assertNotIn("SretCall", cs_text)
            self.assertNotIn("public static class Ui", cs_text)
            self.assertNotIn("public static class Combat", cs_text)
            # XML <summary> comments must not leak raw sigdb symbols or hex RVAs
            for line in cs_text.splitlines():
                if line.lstrip().startswith("///"):
                    self.assertNotIn("items/EquipItem", line)
                    self.assertNotIn("0x", line)
                    self.assertNotIn("\u2014", line)
            # Verify stale() + write_outputs() catches and removes orphan *.gen.cs under HOOKS_CS_DIR
            cs_orphan = t.root / rg.HOOKS_CS_DIR / "Orphan.gen.cs"
            cs_orphan.write_text("// stale\n", encoding="utf-8")
            self.assertTrue(any("Orphan.gen.cs" in b for b in rg.stale(t.root, out)))
            rg.write_outputs(t.root, out)
            self.assertFalse(cs_orphan.exists())
            self.assertEqual(rg.stale(t.root, out), [])

            # Typed C++20 headers: write to temp dir and compile+run a host test exercising every feature!
            cxx = shutil.which("clang++") or shutil.which("g++")
            if cxx:
                with tempfile.TemporaryDirectory(prefix="gf-cpp-") as td:
                    td = Path(td)
                    (td / "game_functions").mkdir()
                    (td / "game_functions.g.h").write_text(out[rg.GATE_FUNCTIONS_ABI], encoding="utf-8")
                    for rel in expected_headers:
                        if rel.startswith(rg.GATE_FUNCTIONS_ABI_DIR + "/"):
                            (td / "game_functions" / Path(rel).name).write_text(out[rel], encoding="utf-8")
                    (td / "gate_functions_schema.g.h").write_text(schema_h, encoding="utf-8")
                    harness = td / "harness.cpp"
                    harness.write_text(
                        '#include <cassert>\n'
                        '#include <cmath>\n'
                        '#include <cstdint>\n'
                        '#include <cstring>\n'
                        '#include <string>\n'
                        '#include "game_functions.g.h"\n'
                        '#include "gate_functions_schema.g.h"\n'
                        'namespace gf = kiln::gate::functions;\n'
                        'struct Mock {\n'
                        '    KilnGameFuncFn sub_fn = nullptr; void* sub_user = nullptr; KilnGameFuncDestroyFn sub_dtor = nullptr;\n'
                        '    KilnGameTapFn tap_fn = nullptr; void* tap_user = nullptr; KilnGameFuncDestroyFn tap_dtor = nullptr;\n'
                        '    KilnGameFuncFakeFn fake_fn = nullptr; void* fake_user = nullptr;\n'
                        '    std::string last_sub_label;\n'
                        '    std::string last_tap_label;\n'
                        '    uint32_t info_state = KILN_GF_STATE_RESOLVED;\n'
                        '    uintptr_t info_addr = 0x140012340ull;\n'
                        '    uint32_t tap_state = KILN_GF_STATE_HOOKED;\n'
                        '    uintptr_t tap_addr = 0x140056780ull;\n'
                        '    int destroyed = 0;\n'
                        '    bool orig_called = false;\n'
                        '};\n'
                        'static Mock g_mock;\n'
                        'static KilnResult KILN_CALL m_info(uint32_t sid, KilnGameFuncInfo* out) {\n'
                        '    std::memset(out, 0, sizeof(*out)); out->size = sizeof(*out); out->stable_id = sid;\n'
                        '    out->state = g_mock.info_state; out->address = g_mock.info_addr; return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_tap_info(uint32_t sid, uint32_t ti, KilnGameFuncTapInfo* out) {\n'
                        '    std::memset(out, 0, sizeof(*out)); out->size = sizeof(*out); out->func_id = sid; out->tap_index = ti;\n'
                        '    out->state = g_mock.tap_state; out->address = g_mock.tap_addr; return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_sub(KilnOwner, const KilnGameFuncSubDesc* d, KilnGameFuncFn fn, void* u, KilnHandle* out) {\n'
                        '    g_mock.sub_fn = fn; g_mock.sub_user = u; g_mock.sub_dtor = d->destroy_user;\n'
                        '    g_mock.last_sub_label = d->label.ptr ? std::string(d->label.ptr, d->label.len) : std::string();\n'
                        '    *out = 101; return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_sub_tap(KilnOwner, const KilnGameFuncTapDesc* d, KilnGameTapFn fn, void* u, KilnHandle* out) {\n'
                        '    g_mock.tap_fn = fn; g_mock.tap_user = u; g_mock.tap_dtor = d->destroy_user;\n'
                        '    g_mock.last_tap_label = d->label.ptr ? std::string(d->label.ptr, d->label.len) : std::string();\n'
                        '    *out = 202; return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_unsub(KilnHandle h) {\n'
                        '    if (h == 101 && g_mock.sub_dtor) { g_mock.sub_dtor(g_mock.sub_user); g_mock.sub_dtor = nullptr; g_mock.destroyed++; }\n'
                        '    if (h == 202 && g_mock.tap_dtor) { g_mock.tap_dtor(g_mock.tap_user); g_mock.tap_dtor = nullptr; g_mock.destroyed++; }\n'
                        '    return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_call(KilnOwner, uint32_t, KilnCallFrame* f) {\n'
                        '    return g_mock.fake_fn ? g_mock.fake_fn(f, g_mock.fake_user) : KILN_ERR_UNAVAILABLE;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_call_orig(KilnGameFuncCall* c) {\n'
                        '    g_mock.orig_called = true; c->flags |= KILN_GF_CALL_ORIG_CALLED;\n'
                        '    c->frame->rax = c->frame->gpr[0]; return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_set_fake(uint32_t, KilnGameFuncFakeFn fn, void* u, KilnHandle* out) {\n'
                        '    g_mock.fake_fn = fn; g_mock.fake_user = u; *out = 303; return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_clear_fake(KilnHandle) {\n'
                        '    g_mock.fake_fn = nullptr; g_mock.fake_user = nullptr; return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_invoke(uint32_t sid, KilnCallFrame* f, uintptr_t caller) {\n'
                        '    KilnGameFuncCall c{sizeof(c), 0, sid, 0, f, caller, 101, nullptr};\n'
                        '    if (g_mock.sub_fn) g_mock.sub_fn(&c, g_mock.sub_user);\n'
                        '    return KILN_OK;\n'
                        '}\n'
                        'static KilnResult KILN_CALL m_trigger(uint32_t, uint32_t, KilnRegisters* r, uintptr_t caller) {\n'
                        '    if (g_mock.tap_fn) g_mock.tap_fn(r, caller, g_mock.tap_user);\n'
                        '    return KILN_OK;\n'
                        '}\n'
                        'int main() {\n'
                        '    KilnGateFunctionsApi api{};\n'
                        '    api.header = {sizeof(api), KILN_GATE_FUNCTIONS_VERSION};\n'
                        '    api.info = &m_info; api.tap_info = &m_tap_info;\n'
                        '    api.subscribe = &m_sub; api.subscribe_tap = &m_sub_tap; api.unsubscribe = &m_unsub;\n'
                        '    api.call = &m_call; api.call_original = &m_call_orig;\n'
                        '    api.set_fake = &m_set_fake; api.clear_fake = &m_clear_fake;\n'
                        '    api.invoke_hook_for_test = &m_invoke; api.trigger_tap_for_test = &m_trigger;\n'
                        '    // Unbound helpers return false / 0\n'
                        '    assert(!gf::is_resolved(gf::items::equipItem::kStableId));\n'
                        '    assert(gf::address_of(gf::items::equipItem::kStableId) == 0);\n'
                        '    assert(!gf::items::equipItem::is_resolved());\n'
                        '    assert(gf::items::equipItem::address() == 0);\n'
                        '    assert(!gf::combat::applyDamage::tap_damageRaw::is_resolved());\n'
                        '    assert(gf::combat::applyDamage::tap_damageRaw::address() == 0);\n'
                        '    gf::bind(&api);\n'
                        '    assert(gf::bound() == &api);\n'
                        '    assert(gf::is_resolved(gf::items::equipItem::kStableId));\n'
                        '    assert(gf::address_of(gf::items::equipItem::kStableId) == 0x140012340ull);\n'
                        '    assert(gf::items::equipItem::is_resolved());\n'
                        '    assert(gf::items::equipItem::address() == 0x140012340ull);\n'
                        '    assert(gf::is_tap_resolved(gf::combat::applyDamage::kStableId, 0));\n'
                        '    assert(gf::tap_address_of(gf::combat::applyDamage::kStableId, 0) == 0x140056780ull);\n'
                        '    assert(gf::combat::applyDamage::tap_damageRaw::is_resolved());\n'
                        '    assert(gf::combat::applyDamage::tap_damageRaw::address() == 0x140056780ull);\n'
                        '    g_mock.info_state = KILN_GF_STATE_UNAVAILABLE;\n'
                        '    assert(!gf::items::equipItem::is_resolved());\n'
                        '    assert(gf::items::equipItem::address() == 0);\n'
                        '    g_mock.info_state = KILN_GF_STATE_RESOLVED;\n'
                        '    g_mock.tap_state = KILN_GF_STATE_UNRESOLVED;\n'
                        '    assert(!gf::combat::applyDamage::tap_damageRaw::is_resolved());\n'
                        '    assert(gf::combat::applyDamage::tap_damageRaw::address() == 0);\n'
                        '    g_mock.tap_state = KILN_GF_STATE_HOOKED;\n'
                        '    assert(kiln::gate::functions_schema::kFunctionCount == 5u);\n'
                        '    // Test set_fake + call\n'
                        '    {\n'
                        '        int dummy = 42;\n'
                        '        auto fk = gf::items::equipItem::set_fake([&](void* out, void*, uint64_t slot, uint8_t eq) -> void* {\n'
                        '            assert(slot == 99 && eq == 5); return out;\n'
                        '        });\n'
                        '        auto res = gf::items::equipItem::call(1, &dummy, nullptr, 99, 5);\n'
                        '        assert(res.ok() && res.value == &dummy);\n'
                        '    }\n'
                        '    // Test sret: true + stack0 + float xmm3\n'
                        '    {\n'
                        '        char sret_buf[12]{};\n'
                        '        auto fk = gf::items::sretCall::set_fake([&](void* out, void* ctx, uint32_t a, float b, uint64_t extra) -> void* {\n'
                        '            assert(out == sret_buf && ctx == reinterpret_cast<void*>(0x42) && a == 7 && std::fabs(b - 1.5f) < 1e-5f && extra == 0x9999ull);\n'
                        '            return out;\n'
                        '        });\n'
                        '        auto res = gf::items::sretCall::call(1, sret_buf, reinterpret_cast<void*>(0x42), 7u, 1.5f, 0x9999ull);\n'
                        '        assert(res.ok() && res.value == sret_buf);\n'
                        '        void* seen_sret = nullptr;\n'
                        '        auto obs = gf::items::sretCall::observe(1, [&](const gf::items::sretCall::Event& ev) {\n'
                        '            seen_sret = ev.sret_out();\n'
                        '            assert(ev.a == 7u && std::fabs(ev.b - 1.5f) < 1e-5f && ev.extra == 0x9999ull);\n'
                        '        });\n'
                        '        auto r2 = gf::items::sretCall::invoke_for_test(sret_buf, reinterpret_cast<void*>(0x42), 7u, 1.5f, 0x9999ull);\n'
                        '        assert(r2.ok() && seen_sret == sret_buf);\n'
                        '    }\n'
                        '    // Test before + cancel + arg mutation + destroy_user\n'
                        '    {\n'
                        '        int seen = 0;\n'
                        '        auto sub = gf::items::equipItem::before(1, [&](gf::items::equipItem::BeforeEvent& ev) {\n'
                        '            seen = ev.equipSlot;\n'
                        '            ev.equipSlot = 7;\n'
                        '            ev.cancel(ev.resultOut);\n'
                        '        });\n'
                        '        int out_buf = 0;\n'
                        '        auto r = gf::items::equipItem::invoke_for_test(&out_buf, nullptr, 12, 3, 0x1234);\n'
                        '        assert(r.ok() && seen == 3 && r.value == &out_buf);\n'
                        '    }\n'
                        '    assert(g_mock.destroyed >= 2);\n'
                        '    // Test override + call_original\n'
                        '    {\n'
                        '        auto sub = gf::items::equipItem::override_fn(1, [&](gf::items::equipItem::OverrideEvent& ev) {\n'
                        '            ev.call_original();\n'
                        '        });\n'
                        '        int out_buf = 0;\n'
                        '        auto r = gf::items::equipItem::invoke_for_test(&out_buf, nullptr, 1, 2, 0x5678);\n'
                        '        assert(r.ok() && g_mock.orig_called && r.value == &out_buf);\n'
                        '    }\n'
                        '    // Test modify tap (scalar + f32)\n'
                        '    {\n'
                        '        auto sub = gf::combat::applyDamage::tap_damageMod::modify(1,\n'
                        '            [](gf::combat::applyDamage::tap_damageMod::ModifyEvent& ev) {\n'
                        '                assert(ev.damage == 100);\n'
                        '                ev.damage = 250;\n'
                        '                ev.scale = 2.5f;\n'
                        '            });\n'
                        '        KilnRegisters regs{};\n'
                        '        regs.rax = 100;\n'
                        '        float s0 = 1.0f; std::memcpy(regs.xmm1.bytes, &s0, sizeof s0);\n'
                        '        assert(gf::combat::applyDamage::tap_damageMod::trigger_for_test(regs, 0x99) == KILN_OK);\n'
                        '        assert(regs.rax == 250);\n'
                        '        float s1 = 0.0f; std::memcpy(&s1, regs.xmm1.bytes, sizeof s1);\n'
                        '        assert(std::fabs(s1 - 2.5f) < 1e-5f);\n'
                        '    }\n'
                        '    // Test xmm128 (16-byte KilnXmm) read and write round-trip\n'
                        '    {\n'
                        '        static_assert(gf::combat::applyDamage::tap_memMutate::kMutatesMemory);\n'
                        '        static_assert(!gf::combat::applyDamage::tap_xmmGuid::kMutatesMemory);\n'
                        '        auto sub = gf::combat::applyDamage::tap_xmmGuid::modify(1,\n'
                        '            [](gf::combat::applyDamage::tap_xmmGuid::ModifyEvent& ev) {\n'
                        '                for (uint8_t i = 0; i < 16; ++i) {\n'
                        '                    assert(ev.guid.bytes[i] == static_cast<uint8_t>(0x10 + i));\n'
                        '                    assert(ev.strView.bytes[i] == static_cast<uint8_t>(0xA0 + i));\n'
                        '                    ev.guid.bytes[i] = static_cast<uint8_t>(0xF0 - i);\n'
                        '                }\n'
                        '            });\n'
                        '        KilnRegisters regs{};\n'
                        '        for (uint8_t i = 0; i < 16; ++i) {\n'
                        '            regs.xmm6.bytes[i] = static_cast<uint8_t>(0x10 + i);\n'
                        '            regs.xmm7.bytes[i] = static_cast<uint8_t>(0xA0 + i);\n'
                        '        }\n'
                        '        assert(gf::combat::applyDamage::tap_xmmGuid::trigger_for_test(regs, 0x77) == KILN_OK);\n'
                        '        for (uint8_t i = 0; i < 16; ++i) {\n'
                        '            assert(regs.xmm6.bytes[i] == static_cast<uint8_t>(0xF0 - i));\n'
                        '            assert(regs.xmm7.bytes[i] == static_cast<uint8_t>(0xA0 + i));\n'
                        '        }\n'
                        '    }\n'
                        '    // Test custom labels vs default labels on entry & tap subscriptions\n'
                        '    {\n'
                        '        auto s1 = gf::items::equipItem::observe(1, [](const gf::items::equipItem::Event&) {});\n'
                        '        assert(g_mock.last_sub_label == "items.equipItem");\n'
                        '        auto s2 = gf::items::equipItem::before(1, [](gf::items::equipItem::BeforeEvent&) {}, 10, 0, "custom/BeforeEquip");\n'
                        '        assert(g_mock.last_sub_label == "custom/BeforeEquip");\n'
                        '        auto s3 = gf::items::equipItem::after(&api, 1, [](gf::items::equipItem::AfterEvent&) {}, 5, 0, "custom/AfterEquip");\n'
                        '        assert(g_mock.last_sub_label == "custom/AfterEquip");\n'
                        '        auto s4 = gf::items::equipItem::override_fn(1, [](gf::items::equipItem::OverrideEvent&) {}, 0, 0, "custom/OverrideEquip");\n'
                        '        assert(g_mock.last_sub_label == "custom/OverrideEquip");\n'
                        '        auto t1 = gf::combat::applyDamage::tap_damageRaw::observe(1, [](const gf::combat::applyDamage::tap_damageRaw::Event&) {});\n'
                        '        assert(g_mock.last_tap_label == "combat.applyDamage.damageRaw");\n'
                        '        auto t2 = gf::combat::applyDamage::tap_damageRaw::observe(1, [](const gf::combat::applyDamage::tap_damageRaw::Event&) {}, 0, 0, "custom/DamageRaw");\n'
                        '        assert(g_mock.last_tap_label == "custom/DamageRaw");\n'
                        '        auto t3 = gf::combat::applyDamage::tap_damageMod::modify(1, [](gf::combat::applyDamage::tap_damageMod::ModifyEvent&) {}, 20, 0, "custom/DamageMod");\n'
                        '        assert(g_mock.last_tap_label == "custom/DamageMod");\n'
                        '    }\n'
                        '    gf::bind(nullptr);\n'
                        '    return 0;\n'
                        '}\n',
                        encoding="utf-8",
                    )
                    exe = td / "harness"
                    for std in ("-std=c++20", "-std=c++23"):
                        res = subprocess.run(
                            [cxx, std, "-Wall", "-Wextra", "-Werror",
                             f"-I{REPO / 'native' / 'core' / 'abi'}", f"-I{td}",
                             str(harness), "-o", str(exe)],
                            capture_output=True, text=True,
                        )
                        self.assertEqual(res.returncode, 0, f"{std} compile failed:\n{res.stderr}")
                    run_res = subprocess.run([str(exe)], capture_output=True, text=True)
                    self.assertEqual(run_res.returncode, 0, f"harness failed:\n{run_res.stderr}")
                    # Also compile a standalone per-area include without umbrella game_functions.g.h
                    area_tu = td / "area_only.cpp"
                    area_tu.write_text('#include "game_functions/combat.g.h"\nint main() { return kiln::gate::functions::combat::applyDamage::tap_xmmGuid::kTapIndex == 2u ? 0 : 1; }\n', encoding="utf-8")
                    res_area = subprocess.run(
                        [cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                         f"-I{REPO / 'native' / 'core' / 'abi'}", f"-I{td}",
                         str(area_tu), "-o", str(td / "area_only")],
                        capture_output=True, text=True,
                    )
                    self.assertEqual(res_area.returncode, 0, f"standalone area compile failed:\n{res_area.stderr}")
        finally:
            t.close()

    def test_regmap_check_wants_no_rows(self):
        t = make_tree()
        try:
            (t.root / "regmap" / "common").mkdir(parents=True)
            (t.root / "regmap" / "common" / "gameFunctions.json").write_text(
                json.dumps({"registry": "gameFunctions", "rows": {}})
            )
            errs = [e for e in regmap_check.check(t.root, None).errors if e.startswith("gameFunctions")]
            self.assertTrue(any("function registry has no regmap rows" in e for e in errs), errs)
            (t.root / "regmap" / "common" / "gameFunctions.json").unlink()
            errs = [e for e in regmap_check.check(t.root, None).errors if e.startswith("gameFunctions")]
            self.assertEqual(errs, [])
        finally:
            t.close()

    def test_hooks_cs_codegen_only_advanced_and_clean_docs(self):
        s = copy.deepcopy(SAMPLE)
        # Add an advanced entry with raw sigdb symbol and hex RVA in doc to ensure C# XML summary stays clean
        s["entries"].append({
            "id": "combat.calcHit",
            "displayName": "Calculate Hit",
            "side": "server",
            "thread": "serverTick",
            "symbol": "server/OnlyFunc",
            "callingConvention": "win64",
            "stability": "advanced",
            "modes": ["call", "override"],
            "doc": "Computes hit result via server/OnlyFunc at 0x14001234 (native/services/combat/hit.cpp).",
            "params": [],
            "returns": "void",
        })
        t = make_tree(s)
        try:
            lock = rg.update_lock(t.root)
            m = rg.load(t.root)
            out = rg.render(m, lock)
            cs_rel = f"{rg.HOOKS_CS_DIR}/GameFunctions.gen.cs"
            self.assertIn(cs_rel, out)
            cs = out[cs_rel]
            self.assertIn("public static class Combat", cs)
            self.assertIn("public static class Items", cs)
            self.assertNotIn("public static class Ui", cs)
            self.assertIn("CalcHit", cs)
            self.assertIn("EquipItem", cs)
            self.assertNotIn("ApplyDamage", cs)
            self.assertNotIn("SretCall", cs)
            self.assertNotIn("GameUiFrame", cs)
            self.assertNotIn("RecordFrame", cs)
            for line in cs.splitlines():
                if line.lstrip().startswith("///"):
                    self.assertNotIn("server/OnlyFunc", line)
                    self.assertNotIn("0x14001234", line)
                    self.assertNotIn("native/services/", line)
                    self.assertNotIn("\u2014", line)
        finally:
            t.close()

    def test_shipped_game_functions_schema(self):
        m = rg.load(REPO)
        self.assertEqual([e for e in m.errors if e.startswith("gameFunctions")], [])
        self.assertIn("gameFunctions", m.registries)
        reg = m.registries["gameFunctions"]
        self.assertTrue(reg.function)
        ids = [r.path for r in reg.rows]
        for expected in ("ui.gameUiFrame", "ui.recordFrame", "ui.dispatchCommand", "ui.commandLoop",
                         "items.equipItem", "combat.applyDamage"):
            self.assertIn(expected, ids)


if __name__ == "__main__":
    unittest.main()

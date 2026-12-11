#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests of tools/typegen/attributes.py (the GameAttributes generator) with no game data.

    python3 -m unittest discover -s tools/typegen/tests -p 'test_attributes.py' -v

The made-up container covers the generator's rules; the checked-in snapshot (tools/typegen/data/attributes.json) is
checked for what the C# relies on, and GameAttributes.g.cs must be exactly what `emit` makes of it.
"""
import json
import sys
import unittest
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
import attributes as A  # noqa: E402

SNAPSHOT = ROOT / "tools/typegen/data/attributes.json"
GENERATED = ROOT / "managed/Kiln.Api/GameAttributes.g.cs"
NPA_FIXTURE = ROOT / "managed/tests/Kiln.Players.Tests/Fixtures/network-player-attributes-27234833.json"


def cmd(op, arg=0xFFFF):
    return (A.OPS.index(op) << 16) | arg


def group(root, vtype, names, ids, calcs=None):
    calcs = calcs or [[] for _ in names]
    return {"index": 0, "root": root, "type": vtype, "names": names, "ids": ids,
            "formulas": [A.formula(c, names, vtype) for c in calcs]}


class Formulas(unittest.TestCase):
    def test_pool_clamp_and_mod_shapes(self):
        names = ["Stamina", "Stamina_Min", "Stamina_Max"]
        self.assertEqual(A.formula([cmd("Load", 0), cmd("Load", 1), cmd("Load", 2), cmd("Clamp")], names, "sint32"),
                         "Clamp(Stamina, Stamina_Min, Stamina_Max)")
        names = ["X", "X_Base", "X_Multiplier", "X_Adder"]
        self.assertEqual(A.formula([cmd("Load", 1), cmd("Load", 2), cmd("Multiply"), cmd("Load", 3), cmd("Add")], names, "float32"),
                         "(X_Base * X_Multiplier) + X_Adder")

    def test_push_constants_follow_the_groups_type(self):
        f = A.formula([cmd("Load", 0), cmd("Push"), 0x3F400000, cmd("Max")], ["A"], "float32")
        self.assertEqual(f, "Max(A, 0.75)")
        f = A.formula([cmd("Load", 0), cmd("Push"), 0xFFFFFFFF, cmd("Max")], ["A"], "sint32")
        self.assertEqual(f, "Max(A, -1)")

    def test_no_formula_and_broken_ones(self):
        self.assertIsNone(A.formula([], ["A"], "float32"))
        self.assertEqual(A.formula([cmd("Add")], ["A"], "float32"), "<unreadable>")


class Names(unittest.TestCase):
    def test_humanize(self):
        self.assertEqual(A.humanize("Threat_Pool0_Decline"), "Threat Pool 0 Decline")
        self.assertEqual(A.humanize("Fog_Max_Adder"), "Shroud Maximum Bonus")
        self.assertEqual(A.humanize("DamageModAgainst_Mage"), "Damage Modifier Against Mage")

    def test_formats(self):
        self.assertEqual(A.fmt("Health_Max_Adder", "sint32", "Health", 0), "Points")
        self.assertEqual(A.fmt("Mana_RechargeTimeout", "sint32", "Mana", 500), "Milliseconds")
        self.assertEqual(A.fmt("FogResistance", "sint32", "FogResistance", 100), "Seconds")
        self.assertEqual(A.fmt("Movement_Sprint", "float32", "Movement", 8.0), "MetersPerSecond")
        self.assertEqual(A.fmt("Movement_Mod", "float32", "Movement", 1.0), "Multiplier")
        self.assertEqual(A.fmt("CritChance_Adder_Melee", "float32", "CritChance", 0.0), "Percent")
        self.assertEqual(A.fmt("DamageSusceptibility_Fire", "float32", "DamageSusceptibility", 1.0), "Susceptibility")
        self.assertEqual(A.fmt("HealingMod_Adder", "float32", "HealingMod", 0.0), "Share")
        self.assertEqual(A.fmt("WeaponCategoryDamageMod_Bow", "float32", "WeaponCategoryDamageMod", 1.0), "Multiplier")
        self.assertEqual(A.fmt("Threat_Pool1", "float32", "Threat", 0.0), "Number")


class StandIns(unittest.TestCase):
    def test_a_stand_in_hashes_to_its_id_and_is_never_a_v4_guid(self):
        for i in (1, 0x12345678, 0xFFFFFFFF, 0x519C89A1):
            g = A.stand_in_guid(i)
            b = uuid.UUID(g).bytes_le
            self.assertEqual(A.fnv1a(b), i)
            self.assertNotEqual(uuid.UUID(g).version, 4)
            self.assertEqual(g, A.stand_in_guid(i))  # deterministic


class Build(unittest.TestCase):
    def setUp(self):
        self.groups = [
            group("Health", "sint32", ["Health", "Health_Max", "Health_Weird"], [0x8EB84995, 0xDC8358BE, 0x11111111],
                  [[cmd("Load", 0), cmd("Load", 1), cmd("Clamp")], [], []]),
            group("ManaRechargeMod", "float32", ["ManaRechargeMod"], [0xD82886D1]),
        ]
        g = str(uuid.UUID("61f22138-a061-4b3f-a15e-35953e731112"))
        self.doc = A.build(self.groups, {"Health": [10, 100, 7]}, {"health": ("Health", 0xAC0F357A)}, {0x8EB84995: g},
                           {"side": "client", "steamBuild": "1", "data": "2"})

    def test_records(self):
        a = {x["name"]: x for x in self.doc["attributes"]}
        self.assertEqual(a["Health"]["displayNameSource"], "screen")
        self.assertEqual(a["Health"]["labelTag"], "0xac0f357a")
        self.assertFalse(a["Health"]["guidStandIn"])
        self.assertEqual(a["Health_Max"]["displayName"], "Maximum Health")  # a row's second attribute: curated
        self.assertEqual(a["Health_Weird"]["displayNameSource"], "derived")
        self.assertTrue(a["Health_Weird"]["guidStandIn"])
        self.assertEqual(A.fnv1a(uuid.UUID(a["Health_Weird"]["guid"]).bytes_le), 0x11111111)
        self.assertEqual(a["Health"]["playerDefault"], 10)
        self.assertEqual(a["Health"]["screenField"], "health")
        self.assertFalse(a["ManaRechargeMod"]["onPlayer"])
        self.assertIsNone(a["ManaRechargeMod"]["playerDefault"])

    def test_emit(self):
        cs = A.emit(self.doc)
        self.assertIn("public static readonly AttributeId Health = new(0x8eb84995u);", cs)
        self.assertIn("public const uint Health_Weird = 0x11111111u;", cs)
        self.assertIn('new(0x8eb84995u, "Health", "Health", DisplayNameSource.Game, 0xac0f357au, "Health", 0, AttributeValueType.Int32,', cs)
        self.assertIn("(stand-in GUID: no game data names it)", cs)
        self.assertIn("not on players", cs)

    def test_emit_refuses_a_duplicate_identifier(self):
        self.doc["attributes"].append(dict(self.doc["attributes"][0]))
        with self.assertRaises(ValueError):
            A.emit(self.doc)

    def test_check_finds_new_gone_and_moved_attributes(self):
        changed = [
            group("Health", "float32", ["Health", "Health_Weird", "Health_New"], [0x8EB84995, 0x11111111, 0x22222222]),
            group("ManaRechargeMod", "float32", ["ManaRechargeMod"], [0xD82886D1]),
        ]
        new, gone, moved = A.diff(self.doc, changed)
        self.assertEqual(new, ["0x22222222 Health_New (Health slot 2, float32)"])
        self.assertEqual(gone, ["0xdc8358be Health_Max"])
        self.assertIn("0x8eb84995 Health: type sint32 -> float32", moved)
        self.assertIn("0x11111111 Health_Weird: slot 2 -> 1", moved)
        self.assertEqual(A.diff(self.doc, self.groups), ([], [], []))


class Snapshot(unittest.TestCase):
    """The checked-in catalog (extracted from client 27234833)."""

    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads(SNAPSHOT.read_text())
        cls.attrs = cls.doc["attributes"]

    def test_every_attribute_once_with_a_guid_that_hashes_to_it(self):
        self.assertEqual(len(self.attrs), 307)
        self.assertEqual(len({x["id"] for x in self.attrs}), 307)
        self.assertEqual(len({x["name"].lower() for x in self.attrs}), 307)
        for x in self.attrs:
            self.assertEqual(A.fnv1a(uuid.UUID(x["guid"]).bytes_le), int(x["id"], 16), x["name"])
            self.assertTrue(x["displayName"].strip(), x["name"])
            self.assertIn(x["type"], ("sint32", "uint32", "float32"))
        self.assertEqual(sum(1 for x in self.attrs if not x["guidStandIn"]), 165)

    def test_the_generated_csharp_is_the_snapshots(self):
        self.assertEqual(GENERATED.read_text(), A.emit(self.doc), "GameAttributes.g.cs was edited by hand or not regenerated: run attributes.py emit")

    def test_screen_fields_exist_in_the_captured_layout(self):
        fields = {f["name"] for f in json.loads(NPA_FIXTURE.read_text())["fields"]}
        for name, (row, field, enc) in A.SCREEN.items():
            if field:
                self.assertIn(field, fields, name)
        for f in A.SHEET_FIELDS:
            self.assertIn(f, fields)

    def test_the_curated_tables_name_real_attributes(self):
        names = {x["name"] for x in self.attrs}
        for table in (A.SCREEN, A.DISPLAY, A.FORMAT):
            for name in table:
                if table is A.FORMAT and name in {x["group"] for x in self.attrs}:
                    continue
                self.assertIn(name, names)
        self.assertLessEqual(A.SCREEN_LABEL_OWNERS, set(A.SCREEN))


if __name__ == "__main__":
    unittest.main()

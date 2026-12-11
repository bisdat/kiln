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

    def test_push_constants_are_integers_in_every_group(self):
        # the engine converts the pushed integer to the group's type: Movement_Mod's clamp pushes 0x64 (100), never the bits of
        # a float (read as float bits it was "1.4013e-43")
        f = A.formula([cmd("Load", 0), cmd("Load0"), cmd("Push"), 100, cmd("Clamp")], ["Movement_Mod"], "float32")
        self.assertEqual(f, "Clamp(Movement_Mod, 0, 100)")
        f = A.formula([cmd("Load", 0), cmd("Push"), 0xFFFFFFFF, cmd("Max")], ["A"], "sint32")
        self.assertEqual(f, "Max(A, -1)")
        f = A.formula([cmd("Load", 0), cmd("Push"), 0xFFFFFFFF, cmd("Max")], ["A"], "uint32")
        self.assertEqual(f, "Max(A, 4294967295)")

    def test_no_formula_and_broken_ones(self):
        self.assertIsNone(A.formula([], ["A"], "float32"))
        self.assertEqual(A.formula([cmd("Add")], ["A"], "float32"), "<unreadable>")


class Names(unittest.TestCase):
    def test_humanize(self):
        self.assertEqual(A.humanize("Threat_Pool0_Decline"), "Threat Pool 0 Decline")
        self.assertEqual(A.humanize("Fog_Max_Adder"), "Shroud Maximum Bonus")
        self.assertEqual(A.humanize("DamageModAgainst_Mage"), "Damage Modifier Against Mage")
        # the curated names' shape: "(Base)" last, "Maximum" and "Minimum" first, the players' words for elements
        self.assertEqual(A.humanize("FishingEndurance_Base"), "Fishing Endurance (Base)")
        self.assertEqual(A.humanize("Durability_Max"), "Maximum Durability")
        self.assertEqual(A.humanize("Fuel_Min"), "Minimum Fuel")
        self.assertEqual(A.humanize("Base"), "Base")
        self.assertEqual(A.humanize("Thing_Lightning"), "Thing Shock")

    def test_curated_names_of_the_element_families(self):
        self.assertEqual(A.DISPLAY["ArmorPoints_Cut"], "Cutting Armor")
        self.assertEqual(A.DISPLAY["ArmorPoints_Lightning_Base"], "Shock Armor (Base)")
        self.assertEqual(A.DISPLAY["DamageSusceptibility_Fog"], "Shroud Resistance")
        self.assertEqual(A.DISPLAY["RangedDamageMod_Magical_Fog"], "Ranged Shroud Damage")
        self.assertEqual(A.DISPLAY["MagicDamageMod_Physical_Pierce"], "Magic Piercing Damage")
        self.assertNotIn("ArmorPoints_Physical", A.SCREEN_LABEL_OWNERS)  # "Physical Protection" heads armour and resistance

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
            self.assertNotEqual(uuid.UUID(g).variant, uuid.RFC_4122)
            self.assertEqual(g, A.stand_in_guid(i))  # deterministic

    def test_a_real_guid_found_later_replaces_the_stand_in_and_both_name_the_attribute(self):
        # a newer build whose data names an attribute that had a stand-in: extract keeps known GUIDs by id and --scan-guids adds
        # the new one; build() then flags it real. The stand-in mods compiled against still hashes to the same id.
        real = "8c6b4b0e-2a41-4e57-9d3a-0b9e2a9d1c55"
        aid = A.fnv1a(uuid.UUID(real).bytes_le)
        g = {"index": 0, "root": "X", "type": "float32", "names": ["X"], "ids": [aid], "formulas": [None]}
        before = A.build([g], {}, {}, {}, {})["attributes"][0]
        after = A.build([g], {}, {}, {aid: real}, {})["attributes"][0]
        self.assertTrue(before["guidStandIn"])
        self.assertFalse(after["guidStandIn"])
        self.assertEqual(after["guid"], real)
        self.assertNotEqual(before["guid"], real)
        self.assertEqual(A.fnv1a(uuid.UUID(before["guid"]).bytes_le), A.fnv1a(uuid.UUID(after["guid"]).bytes_le))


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

    def test_stand_ins_are_the_generators_and_never_a_real_guid(self):
        real = {x["guid"] for x in self.attrs if not x["guidStandIn"]}
        for x in self.attrs:
            u = uuid.UUID(x["guid"])
            if x["guidStandIn"]:
                self.assertEqual(x["guid"], A.stand_in_guid(int(x["id"], 16)), x["name"])  # stable: from the id alone
                self.assertNotIn(x["guid"], real)
                self.assertEqual(u.version, None, x["name"])  # version nibble 0, NCS variant: no game (v4) GUID has that
            else:
                self.assertEqual((u.version, u.variant), (4, uuid.RFC_4122), x["name"])

    def test_display_names_are_unique_and_formulas_readable(self):
        names = [x["displayName"] for x in self.attrs]
        self.assertEqual(len(names), len(set(names)))
        for x in self.attrs:
            self.assertNotIn("e-", x["formula"] or "", x["name"])  # a float-bits misread of a pushed integer
            self.assertNotIn("<", x["formula"] or "", x["name"])
        a = {x["name"]: x for x in self.attrs}
        self.assertEqual(a["Movement_Mod"]["formula"], "Clamp(Movement_Mod, 0, 100)")
        self.assertEqual(a["ArmorPoints_Physical"]["displayName"], "Physical Armor")
        self.assertEqual(a["DamageSusceptibility_Cut"]["displayName"], "Cutting Resistance")

    def test_emit_is_deterministic(self):
        self.assertEqual(A.emit(self.doc), A.emit(json.loads(SNAPSHOT.read_text())))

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

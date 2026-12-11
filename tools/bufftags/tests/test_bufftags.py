# SPDX-License-Identifier: MIT
"""tools/bufftags: the rules against small buff records (python3 -m unittest discover tools/bufftags/tests)."""
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools" / "bufftags"))
import bufftags  # noqa: E402

RULES = json.loads((ROOT / bufftags.RULES).read_text(encoding="utf-8"))


def change(attr, value, op="add"):
    return {"node": "ApplyChange", "attribute": attr, "operation": op, "value": {"kind": "const", "value": value}}


class BuffTagsTest(unittest.TestCase):
    def test_names_and_attributes(self):
        data = {"buffs": {
            str(0x5f425faf): {"name": "Poisoned", "slot": "Debuff", "effects": []},
            str(0x5f5d2f5c): {"name": "Frost Slow", "slot": "Debuff", "effects": [change("Movement_Mod", -0.5)]},
            str(0xe6845bf5): {"name": "Deep Mud", "slot": "TerrainDebuff", "effects": [change("Movement_Mod", -0.3)]},
            str(0x11111111): {"name": "Haste", "slot": "Buff", "effects": [change("Movement_Mod", 0.2)]},
            str(0x22222222): {"name": "Odd", "slot": "Buff", "effects": [change("Movement_Mod", -0.2)]},
            str(0x51098401): {"name": "Shroud Fatigue", "slot": "Debuff", "effects": [change("FogResistance_MaxSubstract", 60)]},
            str(0x33333333): {"name": "Nothing", "slot": "Debuff", "effects": []},
        }}
        out = bufftags.build(data, RULES)["buffs"]
        self.assertEqual(out["0x5f425faf"], ["poison"])
        self.assertEqual(out["0x5f5d2f5c"], ["frost", "slow"])          # rules order, once each
        self.assertEqual(out["0xe6845bf5"], ["slow"])                   # lowered on a terrain debuff
        self.assertNotIn("0x11111111", out)                             # raised: no slow
        self.assertNotIn("0x22222222", out)                             # a buff's attributes are not read
        self.assertEqual(out["0x51098401"], ["shroud"])
        self.assertNotIn("0x33333333", out)

    def test_expressions_and_unknown_tags(self):
        e = {"node": "ApplyChange", "attribute": "Movement_Mod", "operation": "add",
             "value": {"kind": "expr", "op": "mul", "args": [{"kind": "const", "value": -1}, {"kind": "const", "value": 0.4}]}}
        self.assertTrue(bufftags.lowers(e))
        self.assertTrue(bufftags.lowers({"operation": "sub", "value": {"kind": "const", "value": 0.4}}))
        bad = dict(RULES, names={"Poisoned": ["venom"]})
        with self.assertRaises(SystemExit):
            bufftags.build({"buffs": {"1": {"name": "Poisoned", "slot": "Debuff"}}}, bad)

    def test_the_committed_table_is_what_the_committed_input_gives(self):
        # the table regenerates from the repo alone (no file outside it); a stale table fails here
        data = json.loads((ROOT / bufftags.DATA).read_text(encoding="utf-8"))
        want = json.dumps(bufftags.build(data, RULES), indent=1, ensure_ascii=False) + "\n"
        self.assertEqual((ROOT / bufftags.OUT).read_text(encoding="utf-8"), want)
        self.assertEqual(json.loads(want)["data"]["build"], data["meta"]["build"])
        self.assertEqual(bufftags.main(["--check"]), 0)

    def test_extract_keeps_what_the_rules_read(self):
        bundle = {"meta": {"game": "Enshrouded", "build": 7, "other": 1}, "buffs": {
            "20": {"name": "Frost Slow", "slot": "Debuff", "lifetimeS": 5, "calls": ["ApplyChange"],
                   "effects": [change("Movement_Mod", -0.5), {"node": "FetchAttribute", "attribute": "Health"}]},
            "3": {"name": "Rested", "slot": "Rested", "effects": []},
        }}
        data = bufftags.extract(bundle, "test")
        self.assertEqual(data["meta"], {"game": "Enshrouded", "build": 7, "exporter": "test"})
        self.assertEqual(list(data["buffs"]), ["3", "20"])                       # by id
        self.assertEqual(data["buffs"]["3"], {"name": "Rested", "slot": "Rested"})
        self.assertEqual(data["buffs"]["20"]["effects"], [change("Movement_Mod", -0.5)])
        self.assertEqual(json.loads(bufftags.dump_input(data)), data)
        self.assertEqual(bufftags.build(data, RULES)["buffs"], {"0x00000014": ["frost", "slow"]})
        self.assertEqual(bufftags.build(data, RULES)["data"]["build"], 7)

    def test_the_committed_table_names_every_tag_of_the_rules(self):
        table = json.loads((ROOT / bufftags.OUT).read_text(encoding="utf-8"))
        self.assertEqual(table["tags"], RULES["tags"])
        self.assertEqual(table["names"], RULES["names"])
        for tags in table["buffs"].values():
            self.assertTrue(set(tags) <= set(RULES["tags"]))


if __name__ == "__main__":
    unittest.main()

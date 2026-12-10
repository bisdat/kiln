# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for kiln.items.client's equip path (sigdb feature items.client_equip,
sigdb/symbols/client.d/client-item-equip.json); these tests never execute a game binary.

Both moves and equips share UiCommandLoop -> UiHostCommand -> UiDispatch. UiDispatch's equip case
(clientitems/UiEquipCase) allocates keen::ecs::ChangeEquipmentEvent via AllocChangeEquipEvent (with type hash at
ChangeEquipEventHash), stamps clock + local player, copies the UI command's slot (uint64_t InventorySlotId) and
equipment slot (uint8_t EquipmentSlot), and writes type = 0 (Equip; UiUnequipCase writes 1 for Unequip). InputWriter
turns that event into ClientPlayerInput.changeEquipmentAction for the server, which handles both in-place selection
(spells, arrows, ranged weapons, fishing bait when EquipLocationKind == 4) and slot transfers/swaps (armour, rings,
shield, hookshot, glider, backpack).

    KILN_CLIENT_ITEM_MOVES_EXES=<26430625 copy>:...:<27234833 copy> \\
        python3 -I -m unittest tools/sigport/tests/test_client_item_equip.py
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
ENV = "KILN_CLIENT_ITEM_MOVES_EXES"
FRAGMENT = ROOT / "sigdb/symbols/client.d/client-item-equip.json"
SERVICE = ROOT / "native/services/items/client_items.cpp"
FEATURE = "items.client_equip"
EVENT = "keen::ecs::ChangeEquipmentEvent"

# build -> (sha256, equip cmd id, unequip cmd id)
BUILDS = {
    26430625: ("5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77", 0x2F, 0x30),
    27054636: ("9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c", 0x33, 0x34),
    27063612: ("20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d", 0x33, 0x34),
    27093864: ("12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33", 0x33, 0x34),
    27234833: ("598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6", 0x33, 0x34),
}

EVENT_FIELDS = {
    "clientitems/equip_event.player": "playerEntityId",
    "clientitems/equip_event.slot": "inventorySlotId",
    "clientitems/equip_event.eq_slot": "equipmentSlot",
    "clientitems/equip_event.type": "type",
}
COMMAND = {
    "clientitems/equip_cmd.slot": 0x04,
    "clientitems/equip_cmd.eq_slot": 0x0C,
}
EQUIP_SLOTS = [
    ("Vanity_Head", 0), ("Vanity_UpperBody", 1), ("Vanity_Arms", 2), ("Vanity_LowerBody", 3), ("Vanity_Feet", 4),
    ("Armour_Head", 5), ("Armour_UpperBody", 6), ("Armour_Arms", 7), ("Armour_LowerBody", 8), ("Armour_Feet", 9),
    ("Ring0", 10), ("Ring1", 11), ("RangedWeapon", 12), ("Shield", 13), ("Arrow", 14), ("Spell", 15),
    ("FishingBait", 16), ("HookShot", 21), ("Glider", 22), ("Backpack", 23),
]


def reflection(sha):
    doc = json.loads((ROOT / f"sigdb/types/client/{sha}.json").read_text())
    return {t["qualifiedName"]: t for t in doc["types"]}


class ClientItemEquipDefinitions(unittest.TestCase):
    """Fragment shape, build reflection across all 5 builds, and service names."""

    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads(FRAGMENT.read_text())

    def test_the_feature_names_every_equip_symbol_and_constant_and_shared_dispatch(self):
        self.assertEqual("client", self.doc["side"])
        feature = self.doc["features"][FEATURE]
        for name in self.doc["symbols"]:
            self.assertIn(name, feature["symbols"])
        for name in self.doc["constants"]:
            self.assertIn(name, feature["constants"])
        for req in ("clientitems/UiCommandLoop", "clientitems/UiHostCommand", "clientitems/UiDispatch",
                    "@clientitems/UiDispatch.world", "clientitems/GetInputWorld", "@clientitems/GetInputWorld.body",
                    "clientitems/AllocChangeEquipEvent", "clientitems/ChangeEquipEventHash"):
            self.assertIn(req, feature["symbols"])
        for req in ("clientitems/app.client_host", "clientitems/host.client", "clientitems/client.world",
                    "clientitems/client.input", "clientitems/input.world",
                    "clientitems/command.last", "clientitems/command.index_table", "clientitems/command.case_table"):
            self.assertIn(req, feature["constants"])
        # Independent degradation: equip feature does not require UiTransferCase or transfer event/cmd constants
        self.assertNotIn("clientitems/UiTransferCase", feature["symbols"])
        self.assertNotIn("clientitems/event.size", feature["constants"])

        service = SERVICE.read_text()
        for name in [*self.doc["constants"], "clientitems/UiEquipCase", "clientitems/ChangeEquipEventHash"]:
            self.assertIn(f'"{name}"', service, name)
        self.assertIn(f'"{FEATURE}"', service)
        self.assertIn(f'"{EVENT}"', service)

    def test_no_offset_is_fixed_and_votes_agree(self):
        for name, c in self.doc["constants"].items():
            self.assertNotIn("value", c, name)
        for name in ("clientitems/equip_event.player", "clientitems/equip_event.slot", "clientitems/equip_event.eq_slot",
                     "clientitems/equip_event.type", "clientitems/equip_cmd.slot", "clientitems/equip_cmd.eq_slot"):
            self.assertEqual(2, self.doc["constants"][name]["min_votes"], name)

    def test_all_five_builds_reflect_change_equipment_event_and_slots(self):
        for build, (sha, *_rest) in BUILDS.items():
            t = reflection(sha)
            ev = t[EVENT]
            self.assertEqual(24, ev["size"], build)
            self.assertEqual("0xEC1750C7", ev["hash"], build)
            fields = {f["name"]: f["offset"] for f in ev["fields"]}
            self.assertEqual({"playerEntityId": 8, "inventorySlotId": 12, "equipmentSlot": 20, "type": 21},
                             fields, build)
            ce = {v["name"]: v["value"] for v in t["keen::ecs::ChangeEquipment"]["values"]}
            self.assertEqual({"Equip": 0, "Unequip": 1}, ce, build)
            es = {v["name"]: v["value"] for v in t["keen::EquipmentSlot"]["values"]}
            for name, expected in EQUIP_SLOTS:
                self.assertEqual(expected, es.get(name), (build, name))

    def test_the_server_composition_has_no_client_equip(self):
        doc = merged(ROOT / "sigdb/symbols/server.json")
        self.assertNotIn(FEATURE, doc.get("features", {}))


class ClientItemEquipSignatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths = [p for p in os.environ.get(ENV, "").split(":") if p]
        if not paths:
            raise unittest.SkipTest(
                f"set {ENV} to read-only copies of enshrouded.exe 26430625 / 27054636 / 27063612 / 27093864 / 27234833")
        cls.exes = {}
        for p in paths:
            sha = hashlib.sha256(Path(p).read_bytes()).hexdigest()
            build = next((b for b, v in BUILDS.items() if v[0] == sha), None)
            if build is None:
                raise AssertionError(f"{p}: sha256 {sha} is none of the five known client builds")
            cls.exes[build] = Path(p)

    def each(self):
        for build, exe in sorted(self.exes.items()):
            image = Image(exe)
            doc = merged(ROOT / "sigdb/symbols/client.json")
            resolver = Resolver(image, doc)
            yield build, image, resolver, resolver.run()

    def test_equip_feature_resolves_with_reflection_and_degrades_independently(self):
        base_doc = merged(ROOT / "sigdb/symbols/client.json")
        for build, image, _resolver, (syms, consts, features) in self.each():
            sha, *_ = BUILDS[build]
            self.assertTrue(features[FEATURE], build)
            self.assertTrue(features["items.client_moves"], build)
            self.assertEqual(0x1D0, consts["clientitems/client.world"]["value"], build)
            self.assertEqual(0x47D4E0 if build == 26430625 else 0x480AF0, consts["clientitems/client.input"]["value"], build)
            self.assertEqual(8, consts["clientitems/input.world"]["value"], build)
            for name, expected in COMMAND.items():
                self.assertEqual(expected, consts[name]["value"], (build, name))
            ref = reflection(sha)
            fields = {f["name"]: f["offset"] for f in ref[EVENT]["fields"]}
            for capture, field in EVENT_FIELDS.items():
                self.assertEqual(fields[field], consts[capture]["value"], (build, capture))
            self.assertEqual(ref[EVENT]["size"], consts["clientitems/equip_event.size"]["value"], build)
            hash_rva = syms["clientitems/ChangeEquipEventHash"]["rva"]
            hash_val = struct.unpack_from("<I", image.img, hash_rva)[0]
            self.assertEqual(int(ref[EVENT]["hash"], 16), hash_val, build)

            # Breaking UiTransferCase must leave items.client_equip enabled
            broken_moves = copy.deepcopy(base_doc)
            broken_moves["symbols"]["clientitems/UiTransferCase"]["find"][0]["pattern"] = "0F 0B DE AD BE EF"
            _, _, feats_m = Resolver(image, broken_moves).run()
            self.assertFalse(feats_m["items.client_moves"], build)
            self.assertTrue(feats_m[FEATURE], build)

            # Breaking UiEquipCase must leave items.client_moves enabled
            broken_equip = copy.deepcopy(base_doc)
            broken_equip["symbols"]["clientitems/UiEquipCase"]["find"][0]["pattern"] = "0F 0B DE AD BE EF"
            _, _, feats_e = Resolver(image, broken_equip).run()
            self.assertTrue(feats_e["items.client_moves"], build)
            self.assertFalse(feats_e[FEATURE], build)

    def test_the_jump_tables_lead_one_command_id_to_equip_and_unequip_cases(self):
        for build, image, _resolver, (syms, consts, _features) in self.each():
            _sha, equip_cmd, unequip_cmd = BUILDS[build]
            img = image.img
            last = consts["clientitems/command.last"]["value"]
            index_at = consts["clientitems/command.index_table"]["value"]
            case_at = consts["clientitems/command.case_table"]["value"]
            equip_rva = syms["clientitems/UiEquipCase"]["rva"]
            unequip_rva = syms["clientitems/UiUnequipCase"]["rva"]
            equip_ids = [i + 1 for i in range(last + 1)
                         if struct.unpack_from("<I", img, case_at + 4 * img[index_at + i])[0] == equip_rva]
            unequip_ids = [i + 1 for i in range(last + 1)
                           if struct.unpack_from("<I", img, case_at + 4 * img[index_at + i])[0] == unequip_rva]
            self.assertEqual([equip_cmd], equip_ids, build)
            self.assertEqual([unequip_cmd], unequip_ids, build)
            self.assertGreater(equip_rva, syms["clientitems/UiDispatch"]["rva"], build)
            self.assertGreater(unequip_rva, equip_rva, build)


if __name__ == "__main__":
    unittest.main()

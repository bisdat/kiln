# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for kiln.items.client's moves (sigdb feature items.client_moves,
sigdb/symbols/client.d/client-item-moves.json); these tests never execute a game binary.

The path is GreeneyeDS's (MIT, enshrouded-quick-deposit src/client.cpp and find-enshrouded src/find.cpp): the per-frame UI
command loop hands each command to the client host, whose default case calls UiDispatch(client, cmd); UiDispatch's transfer
case turns the command into a keen::ecs::TransferItemToInventoryEvent in the client world, which the client's input action
writer sends to the server. Kiln captures every offset per build; the command id is not in the case's code, so kiln-items
finds it at run time in UiDispatch's two jump tables (native/services/items/client_items_logic.h command_of). These tests
check, on each build: the fragment resolves once with the offsets Quick Deposit compiled in for 26430625, the event offsets
are the reflection's, and the jump tables lead exactly one command id to the transfer case (0x2c, then 0x30).

    KILN_CLIENT_ITEM_MOVES_EXES=<26430625 copy>:...:<27093864 copy>:<27234833 copy> \\
        python3 -I -m unittest tools/sigport/tests/test_client_item_moves.py
(any subset of the three, in any order; each is matched to its build by its sha256)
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
from game_functions import symbols_bound_in

ROOT = Path(__file__).resolve().parents[3]
ENV = "KILN_CLIENT_ITEM_MOVES_EXES"
FRAGMENT = ROOT / "sigdb/symbols/client.d/client-item-moves.json"
SERVICE = ROOT / "native/services/items/client_items.cpp"
FEATURE = "items.client_moves"
EVENT = "keen::ecs::TransferItemToInventoryEvent"
# build -> (sha256, the transfer command id, the client host and client input offsets). Static reads of each exe.
BUILDS = {
    26430625: ("5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77", 0x2C, 0x352A0, 0x47D4E0),
    27054636: ("9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c", 0x30, 0x358E0, 0x480AF0),
    27063612: ("20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d", 0x30, 0x358E0, 0x480AF0),
    27093864: ("12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33", 0x30, 0x358E0, 0x480AF0),
    27234833: ("598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6", 0x30, 0x358E0, 0x480AF0),
}
# capture -> the event field the service checks it against by name (client_items.cpp kEventFields)
EVENT_FIELDS = {"clientitems/event.player": "playerEntityId", "clientitems/event.target": "targetInventoryId",
                "clientitems/event.target_slot": "targetSlotId", "clientitems/event.source": "sourceInventoryId",
                "clientitems/event.source_slot": "sourceSlotId", "clientitems/event.type": "type",
                "clientitems/event.flags": "flags", "clientitems/event.amount": "amount"}
# Quick Deposit's compiled-in command layout (26430625): every build since keeps it
COMMAND = {"clientitems/cmd.flag_index": 0x04, "clientitems/cmd.flag_on": 0x08, "clientitems/cmd.target": 0x0C,
           "clientitems/cmd.target_slot": 0x10, "clientitems/cmd.source": 0x18, "clientitems/cmd.source_slot": 0x1C,
           "clientitems/cmd.type": 0x24, "clientitems/cmd.amount": 0x26}


def reflection(sha):
    doc = json.loads((ROOT / f"sigdb/types/client/{sha}.json").read_text())
    return {t["qualifiedName"]: t for t in doc["types"]}


class ClientItemMovesDefinitions(unittest.TestCase):
    """What needs no exe: the fragment's shape, the reflection of the three builds, the service's names."""

    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads(FRAGMENT.read_text())

    def test_the_feature_names_every_symbol_and_constant_and_the_service_reads_them(self):
        self.assertEqual("client", self.doc["side"])
        feature = self.doc["features"][FEATURE]
        self.assertEqual(set(self.doc["constants"]), set(feature["constants"]))
        for name in self.doc["symbols"]:
            self.assertIn(name, feature["symbols"])
        service = SERVICE.read_text()
        bound = symbols_bound_in(service)  # the command loop and dispatch come through kiln.gate.functions now
        for name in [*self.doc["constants"], "clientitems/UiCommandLoop", "clientitems/UiDispatch",
                     "clientitems/UiTransferCase"]:
            self.assertTrue(f'"{name}"' in service or name in bound, name)
        self.assertIn(f'"{FEATURE}"', service)
        self.assertIn(f'"{EVENT}"', service)

    def test_no_offset_is_fixed(self):
        for name, c in self.doc["constants"].items():
            self.assertNotIn("value", c, name)
        self.assertEqual(2, self.doc["constants"]["clientitems/event.flags"]["min_votes"])
        self.assertEqual(2, self.doc["constants"]["clientitems/client.input"]["min_votes"])

    def test_the_three_builds_reflect_the_event_the_case_fills(self):
        for build, (sha, *_rest) in BUILDS.items():
            t = reflection(sha)
            fields = {f["name"]: f["offset"] for f in t[EVENT]["fields"]}
            self.assertEqual(40, t[EVENT]["size"], build)
            self.assertEqual({"playerEntityId": 8, "targetInventoryId": 12, "targetSlotId": 16, "sourceInventoryId": 24,
                              "sourceSlotId": 28, "type": 36, "flags": 37, "amount": 38}, fields, build)
            actions = {v["name"]: v["value"] for v in t["keen::InventoryActionType"]["values"]}
            self.assertEqual({"One": 0, "Half": 1, "All": 2, "CustomAmount": 3, "Destroy": 4}, actions, build)
            flags = {v["name"]: v["value"] for v in t["keen::ecs::TransferItemToInventoryFlag"]["values"]}
            self.assertEqual({"Gifting": 0, "RefillStacks": 1, "MoveAllStacks": 2, "ToActionbar": 3, "ToBackpack": 4}, flags,
                             build)
            # KilnSlotId is the game's InventorySlotId: entity at 0, the slot's index at 4
            slot = {f["name"]: f["offset"] for f in t["keen::InventorySlotId"]["fields"]}
            self.assertEqual({"entityId": 0, "slotIndex": 4}, slot, build)

    def test_the_server_composition_has_no_client_moves(self):
        doc = merged(ROOT / "sigdb/symbols/server.json")
        self.assertNotIn(FEATURE, doc.get("features", {}))


class ClientItemMovesSignatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths = [p for p in os.environ.get(ENV, "").split(":") if p]
        if not paths:
            raise unittest.SkipTest(f"set {ENV} to read-only copies of enshrouded.exe 26430625 / 27054636 / 27063612 / 27093864 / 27234833")
        cls.exes = {}
        for p in paths:
            sha = hashlib.sha256(Path(p).read_bytes()).hexdigest()
            build = next((b for b, v in BUILDS.items() if v[0] == sha), None)
            if build is None:
                raise AssertionError(f"{p}: sha256 {sha} is none of the three client builds")
            cls.exes[build] = Path(p)

    def each(self):
        for build, exe in sorted(self.exes.items()):
            image = Image(exe)
            resolver = Resolver(image, merged(ROOT / "sigdb/symbols/client.json"))
            yield build, image, resolver, resolver.run()

    def test_the_feature_resolves_with_the_offsets_and_the_reflection(self):
        for build, image, resolver, (syms, consts, features) in self.each():
            sha, _command, host, client_input = BUILDS[build]
            self.assertTrue(features[FEATURE], build)
            got = {name: consts[name]["value"] for name in COMMAND}
            self.assertEqual(COMMAND, got, build)
            self.assertEqual(host, consts["clientitems/app.client_host"]["value"], build)
            self.assertEqual(0x1B8, consts["clientitems/host.client"]["value"], build)
            self.assertEqual(0x1D0, consts["clientitems/client.world"]["value"], build)
            self.assertEqual(client_input, consts["clientitems/client.input"]["value"], build)
            self.assertEqual(8, consts["clientitems/input.world"]["value"], build)
            self.assertEqual(consts["client/input.world"]["value"], consts["clientitems/input.world"]["value"], build)
            fields = {f["name"]: f["offset"] for f in reflection(sha)[EVENT]["fields"]}
            for capture, name in EVENT_FIELDS.items():
                self.assertEqual(fields[name], consts[capture]["value"], (build, capture))
            self.assertEqual(reflection(sha)[EVENT]["size"], consts["clientitems/event.size"]["value"], build)
            # each pattern matches once in .text (the scoped ones inside their function)
            doc = json.loads(FRAGMENT.read_text())
            for name in ("clientitems/UiDispatch",):
                pattern = doc["symbols"][name]["find"][0]["pattern"]
                self.assertEqual(1, len(resolver.scan(parse(pattern)[0], resolver.text_lo, resolver.text_hi, 3)), name)
            dispatch_rva = syms["clientitems/UiDispatch"]["rva"]
            world_pat = doc["symbols"]["@clientitems/UiDispatch.world"]["find"][0]["pattern"]
            self.assertEqual(1, len(resolver.scan(parse(world_pat)[0], dispatch_rva, dispatch_rva + 256, 3)), build)
            get_in_rva = syms["clientitems/GetInputWorld"]["rva"]
            body_pat = doc["symbols"]["@clientitems/GetInputWorld.body"]["find"][0]["pattern"]
            self.assertEqual(1, len(resolver.scan(parse(body_pat)[0], get_in_rva, get_in_rva + 8, 3)), build)
            loops = [len(resolver.scan(parse(s["pattern"])[0], resolver.text_lo, resolver.text_hi, 3))
                     for s in doc["symbols"]["clientitems/UiCommandLoop"]["find"]]
            self.assertEqual(1, sum(loops), build)  # one strategy per build line, never both

    def test_the_jump_tables_lead_one_command_id_to_the_transfer_case(self):
        for build, image, _resolver, (syms, consts, _features) in self.each():
            _sha, command, _host, _world = BUILDS[build]
            img = image.img
            last = consts["clientitems/command.last"]["value"]
            index_at = consts["clientitems/command.index_table"]["value"]
            case_at = consts["clientitems/command.case_table"]["value"]
            transfer = syms["clientitems/UiTransferCase"]["rva"]
            ids = [i + 1 for i in range(last + 1)
                   if struct.unpack_from("<I", img, case_at + 4 * img[index_at + i])[0] == transfer]
            self.assertEqual([command], ids, build)
            # the case is inside UiDispatch, after its table jump
            self.assertGreater(transfer, syms["clientitems/UiDispatch"]["rva"], build)


if __name__ == "__main__":
    unittest.main()

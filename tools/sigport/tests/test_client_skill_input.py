# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for kiln.client.skill_input (sigdb feature client.skill_input_sites,
sigdb/symbols/client.d/client-skill-input.json, docs/re/abilities.md "The client side of a skill request"); these tests
never execute a game binary.

The game's skill screens post UnlockSkillEvent (skill 0 = reset all) / UnlearnSkillEvent into the client world; the
client frame's input action writer (after the step's input message) writes the local player's event into
ClientPlayerInput.data.unlockSkillAction, stamped by client/WorldStepOf. kiln.client.skill_input writes a mod's request
there at its observation of the local input writer, before the message: the fragment pins the game's two stores, captures
the record's offsets and the stamp's getter; the core checks both against the reflection and client/WorldStepOf.

    KILN_SKILL_INPUT_CLIENT_EXES=<26430625 copy>:...:<27093864 copy>:<27234833 copy> \\
        python3 -I -m unittest tools/sigport/tests/test_client_skill_input.py
(any subset of the three, in any order; each is matched to its build by its sha256)
"""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from peimg import Image
from sides import merged
from sigdb_check import Resolver, parse

ROOT = Path(__file__).resolve().parents[3]
ENV = "KILN_SKILL_INPUT_CLIENT_EXES"
FRAGMENT = ROOT / "sigdb/symbols/client.d/client-skill-input.json"
CORE = ROOT / "native/core/src/services/client_skill_input.cpp"
SERVICE = ROOT / "native/core/src/services/client_skill_input_service.cpp"
# build -> (sha256, the input action writer, its two version stores, the client frame's writer / message / action writer
# calls). Static reads of each exe (out/skills-client-request/static/trace.txt).
BUILDS = {
    26430625: ("5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77", 0x3AF670, (0x3B12B6, 0x3B1388),
               (0x87A778, 0x87A810, 0x87A94D)),
    27054636: ("9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c", 0x3B3F70, (0x3B5BCB, 0x3B5C9D),
               (0x880B81, 0x880C1A, 0x880D5B)),
    27063612: ("20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d", 0x3B3F70, (0x3B5BCB, 0x3B5C9D),
               (0x880B41, 0x880BDA, 0x880D1B)),
    27093864: ("12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33", 0x3B40A0, (0x3B5CFB, 0x3B5DCD),
               (0x880C41, 0x880CDA, 0x880E1B)),
    27234833: ("598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6", 0x3B4200, (0x3B5E5B, 0x3B5F2D),
               (0x881031, 0x8810CA, 0x88120B)),
}
NAMES = {"client/cpi.unlock_skill": "skillId", "client/cpi.unlock_unlearn": "unlearnSkill",
         "client/cpi.unlock_reset": "resetAllSkills", "client/cpi.unlock_version": "versionData"}


def reflection(sha):
    doc = json.loads((ROOT / f"sigdb/types/client/{sha}.json").read_text())
    return {t["qualifiedName"]: t for t in doc["types"]}


def field(types, qualified, name):
    return next(f for f in types[qualified]["fields"] if f["name"] == name)


class SkillInputDefinitions(unittest.TestCase):
    """What needs no exe: the fragment's shape, the reflection of the three builds, the core's checks."""

    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads(FRAGMENT.read_text())

    def test_the_feature_names_what_the_service_reads(self):
        self.assertEqual("client", self.doc["side"])
        feature = self.doc["features"]["client.skill_input_sites"]
        for name in ["@client/SkillActionWrite", "client/SkillActionStamp", "client/InputObserved", "client/WorldStepOf",
                     "GetComponent"]:
            self.assertIn(name, feature["symbols"])
        self.assertTrue(set(self.doc["constants"]) <= set(feature["constants"]))
        service = SERVICE.read_text()
        for name in [*self.doc["constants"], "client/SkillActionStamp", "client/WorldStepOf", "GetComponent"]:
            self.assertIn(f'"{name}"', service, name)
        # the stamp is its own capture: a disagreement turns this feature off, never client.input_observation
        patterns = " ".join(s["pattern"] for s in self.doc["symbols"]["@client/SkillActionWrite"]["find"])
        self.assertNotIn("{client/WorldStepOf:rel32}", patterns)
        self.assertNotIn("{client/input.", patterns)

    def test_no_offset_is_fixed_every_one_is_captured_from_both_blocks(self):
        for name, c in self.doc["constants"].items():
            self.assertNotIn("value", c, name)
        self.assertEqual(2, self.doc["constants"]["client/cpi.unlock_version"]["min_votes"])
        self.assertEqual(2, self.doc["constants"]["client/cpi.unlock_skill"]["min_votes"])

    def test_the_three_builds_reflect_the_action_where_the_game_stores_it(self):
        for build, (sha, *_rest) in BUILDS.items():
            t = reflection(sha)
            base = field(t, "keen::ecs::ClientPlayerInput", "data")["offset"] + \
                field(t, "keen::ecs::ClientPlayerInputData", "unlockSkillAction")["offset"]
            got = {k: base + field(t, "keen::ecs::UnlockSkillAction", v)["offset"] for k, v in NAMES.items()}
            self.assertEqual({"client/cpi.unlock_skill": 0x178, "client/cpi.unlock_unlearn": 0x17C,
                              "client/cpi.unlock_reset": 0x17D, "client/cpi.unlock_version": 0x180}, got, build)
            self.assertEqual(88, field(t, "keen::ecs::ServerConsumedPlayerInput", "consumedUnlockSkillAction")["offset"])
            # the server's per-action consumed versions are not sent back: NetworkConsumedPlayerInput adds no field
            self.assertEqual([], t["keen::ecs::NetworkConsumedPlayerInput"]["fields"], build)
            events = {e: t[e] for e in ("keen::ecs::UnlockSkillEvent", "keen::ecs::UnlearnSkillEvent")}
            for e in events.values():
                self.assertEqual({"playerEntityId": 8, "skillId": 12}, {f["name"]: f["offset"] for f in e["fields"]})

    def test_the_core_writes_the_step_before_after_the_action_and_resolves_by_name(self):
        src = CORE.read_text()
        self.assertIn("const uint32_t version = o.step - 1;", src)
        body = src[src.index("// The action first, the version last"):]
        body = body[:body.index("g_written")]
        self.assertLess(body.index("l.skill"), body.index("l.version"))
        self.assertIn('"keen::ecs::ClientPlayerInput"', src)
        self.assertIn('"unlockSkillAction"', src)
        self.assertIn("s.stamp != s.step_of", src)

    def test_the_server_composition_has_no_skill_input(self):
        doc = merged(ROOT / "sigdb/symbols/server.json")
        self.assertNotIn("client.skill_input_sites", doc.get("features", {}))


class SkillInputSignatures(unittest.TestCase):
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
            yield build, image, Resolver(image, merged(ROOT / "sigdb/symbols/client.json"))

    def test_both_blocks_match_once_and_capture_the_offsets(self):
        for build, image, resolver in self.each():
            syms, consts, features = resolver.run()
            self.assertTrue(syms["@client/SkillActionWrite"]["ok"], build)
            for name, value in {"client/cpi.unlock_skill": 0x178, "client/cpi.unlock_unlearn": 0x17C,
                                "client/cpi.unlock_reset": 0x17D, "client/cpi.unlock_version": 0x180}.items():
                self.assertEqual((True, value), (consts[name]["ok"], consts[name]["value"]), (build, name))
            for strategy in json.loads(FRAGMENT.read_text())["symbols"]["@client/SkillActionWrite"]["find"]:
                self.assertEqual(1, len(resolver.scan(parse(strategy["pattern"])[0], resolver.text_lo, resolver.text_hi, 3)))
            # the stamp's getter: mov eax, [rcx + input.step]; ret, and the observation's own getter where it resolves
            stamp = syms["client/SkillActionStamp"]["rva"]
            body = bytes(image.img[stamp:stamp + 7])
            self.assertEqual((b"\x8b\x81", b"\xc3"), (body[:2], body[6:7]), build)
            if syms.get("client/WorldStepOf", {}).get("ok"):
                self.assertEqual(syms["client/WorldStepOf"]["rva"], stamp, build)
                self.assertTrue(features["client.skill_input_sites"], build)
                self.assertEqual(consts["client/input.step"]["value"], struct.unpack_from("<I", body, 2)[0])
            else:  # 26430625: client.input_observation is off in this tree (the 27054636 port of @client/InputSample.calls)
                self.assertFalse(features["client.skill_input_sites"], build)

    def test_the_blocks_are_the_input_action_writers_after_the_message(self):
        for build, image, resolver in self.each():
            sha, writer, stores, (call_writer, call_message, call_actions) = BUILDS[build]
            img = image.img
            for at in stores:  # call stamp; mov [r14 + version], eax
                self.assertEqual(bytes.fromhex("41 89 86 80 01 00 00"), bytes(img[at:at + 7]), (build, hex(at)))
                self.assertEqual(0xE8, img[at - 5])
            for call, target in ((call_actions, writer),):
                self.assertEqual(0xE8, img[call])
                self.assertEqual(target, call + 5 + struct.unpack_from("<i", img, call + 1)[0], build)
            syms, _, _ = resolver.run()
            self.assertEqual(syms["client/InputWriter"]["rva"], call_writer + 5 + struct.unpack_from("<i", img, call_writer + 1)[0])
            self.assertEqual(syms["client/InputMessage"]["rva"], call_message + 5 + struct.unpack_from("<i", img, call_message + 1)[0])
            self.assertLess(call_writer, call_message)
            self.assertLess(call_message, call_actions)

    def test_a_moved_store_turns_only_this_feature_off(self):
        for build, image, _ in self.each():
            sha, writer, (unlock, unlearn), _calls = BUILDS[build]
            img = bytearray(image.img)
            img[unlock + 3:unlock + 7] = struct.pack("<I", 0x184)  # the unlock block's version store moved
            image.img = img
            syms, consts, features = Resolver(image, merged(ROOT / "sigdb/symbols/client.json")).run()
            self.assertFalse(features["client.skill_input_sites"], build)
            self.assertFalse(consts["client/cpi.unlock_version"]["ok"], build)
            if build != 26430625:
                self.assertTrue(features["client.input_observation"], build)


if __name__ == "__main__":
    unittest.main()

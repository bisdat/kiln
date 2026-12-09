# SPDX-License-Identifier: MIT
"""Read-only checks for kiln.render's world-faces depth tap (0.2.0-dev.32.16, K4; sigdb feature ui.world_faces.depth in
sigdb/symbols/client.d/world-faces.json; native/services/ui/faces_depth.cpp; docs/kiln/render.md "World faces").
These tests never execute a game binary.

The tap reads the game's scene depth where its upscaler pass reads it: after PassRecord it declares the depth texture
with the FSR 3 branch's own input use (DeclareUse), flushes the barriers with the DLSS branch's mask and writes a
command of its own the way the DLSS branch writes its command 0x2c; its CmdExecute link copies the depth when that
command runs. The S5 scope rule: every name the fragment adds is an input of ui.world_faces.depth only, and losing any
of them holds exactly that feature (upscale.swap and every other feature keep their state).

    KILN_WORLD_FACES_CLIENT_EXES=<26430625 copy>:...:<27093864 copy>:<27234833 copy> \\
        python3 -I -m unittest discover -s tools/sigport/tests -p test_world_faces_depth.py
(any subset, any order; matched to its build by sha256. Without the variable the copies under
/mnt/Dongus/kiln-wave/sfi/out/binaries are read when they exist.)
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
from sigdb_check import HOLE, Resolver

ROOT = Path(__file__).resolve().parents[3]
BIN = Path("/mnt/Dongus/kiln-wave/sfi/out/binaries")
FRAGMENT = ROOT / "sigdb/symbols/client.d/world-faces.json"
FEATURE = "ui.world_faces.depth"
# build -> (sha256, FsrDepthUseCall, DeclareUse, DlssFlushMask, DlssChunkAdvance, PassRecord)
BUILDS = {
    26430625: ("5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77", 0x11ABC3, 0x4CF00, 0x11A976, 0x11AA4B, 0x11A870),
    27054636: ("9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c", 0x11C519, 0x4EDD0, 0x11C2D9, 0x11C39B, 0x11C020),
    27063612: ("20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d", 0x11C519, 0x4EDD0, 0x11C2D9, 0x11C39B, 0x11C020),
    27093864: ("12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33", 0x11C409, 0x4EDD0, 0x11C1C9, 0x11C28B, 0x11BF10),
    27234833: ("598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6", 0x11C459, 0x4EDD0, 0x11C219, 0x11C2DB, 0x11BF60),
}
# the same on every measured client
CONSTANTS = {
    "upscale/client.fsr.input_kind": 7, "upscale/client.fsr.input_use": 0x8490, "upscale/client.in.depth": 0x20,
    "upscale/client.in.render": 0x70, "upscale/client.in.near": 0x94, "upscale/client.in.far": 0x90,
    "upscale/client.flush.mask_lo": 0xFFFFFFFF, "upscale/client.flush.mask_hi": 7, "upscale/client.chunk.end": 0x10,
    "upscale/client.chunk.write": 8, "upscale/client.chunk.count": 0x18, "upscale/client.cmd.type_at": 2,
}
OWN = ["upscale/client.FsrDepthUseCall", "@upscale/client.in.handles", "@upscale/client.in.sizes", "@upscale/client.in.planes",
       "upscale/client.DlssFlushMask", "upscale/client.DlssChunkAdvance", "@upscale/client.cmd.header"]
# what the tap's code reads from upscale.json (shared with upscale.swap, which keeps its own lists)
SHARED_SYMBOLS = ["upscale/client.PassRecord", "upscale/client.CmdExecute", "upscale/client.FlushBarriers",
                  "upscale/client.CmdChunkAlloc", "upscale/client.ResolveHandle"]
SHARED_CONSTANTS = ["upscale/client.cmd.last", "upscale/client.ctx.writer", "upscale/client.writer.chunk", "upscale/client.tex.view",
                    "upscale/client.tex.width", "upscale/client.tex.height", "upscale/client.tex.format"]


def clients():
    listed = [p for p in os.environ.get("KILN_WORLD_FACES_CLIENT_EXES", "").split(os.pathsep) if p]
    paths = listed or [str(p) for p in (BIN / f"client-{b}/enshrouded.exe" for b in BUILDS) if p.is_file()]
    out = []
    for path in paths:
        sha = hashlib.sha256(Path(path).read_bytes()).hexdigest()
        build = next((b for b, row in BUILDS.items() if row[0] == sha), None)
        if build is None:
            raise AssertionError(f"{path} is not a measured client build ({sha[:8]})")
        out.append((build, Image(path)))
    return out


def captured_by(doc, name):
    """(symbols, constants) the definition `name` captures in its patterns."""
    syms, consts = set(), set()
    for f in doc["symbols"][name]["find"]:
        for hole, kind in HOLE.findall(f["pattern"]):
            (syms if kind == "rel32" else consts).add(hole)
    return syms, consts


class WorldFacesDefinitions(unittest.TestCase):
    """What needs no exe: the fragment's shape, the feature's exact lists and the S5 scope."""

    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads(FRAGMENT.read_text())
        cls.client = merged(ROOT / "sigdb/symbols/client.json")

    def test_the_feature_lists_exactly_what_the_tap_reads(self):
        self.assertEqual("client", self.doc["side"])
        self.assertNotIn("extends", self.doc)
        feature = self.doc["features"][FEATURE]
        self.assertEqual(sorted(SHARED_SYMBOLS + ["upscale/client.DeclareUse"] + OWN), sorted(feature["symbols"]))
        self.assertEqual(sorted(SHARED_CONSTANTS + list(CONSTANTS)), sorted(feature["constants"]))
        self.assertEqual(sorted(OWN), sorted(self.doc["symbols"]))
        self.assertEqual(sorted(CONSTANTS), sorted(self.doc["constants"]))
        self.assertEqual(2, self.doc["constants"]["upscale/client.cmd.type_at"]["min_votes"])  # the writer's and the executor's

    def test_every_capture_is_read_by_the_feature(self):
        feature = self.doc["features"][FEATURE]
        for name in OWN:
            syms, consts = captured_by(self.doc, name)
            self.assertLessEqual(syms, set(feature["symbols"]), name)
            self.assertLessEqual(consts, set(feature["constants"]), name)

    def test_no_other_feature_reads_a_name_of_the_fragment(self):
        own_names = set(OWN) | set(CONSTANTS) | {"upscale/client.DeclareUse"}
        for name, f in self.client["features"].items():
            if name == FEATURE:
                continue
            self.assertFalse(own_names & (set(f.get("symbols", [])) | set(f.get("constants", []))), name)

    def test_a_lost_definition_holds_exactly_the_feature(self):
        # the names a lost definition takes with it (its captures, the constants that then miss a vote) are read by
        # ui.world_faces.depth and by no other feature
        for name in OWN:
            syms, consts = captured_by(self.doc, name)
            lost = {name} | syms | consts
            held = {f for f, d in self.client["features"].items() if lost & (set(d.get("symbols", [])) | set(d.get("constants", [])))}
            self.assertEqual({FEATURE}, held, name)

    def test_upscale_swap_is_unchanged(self):
        swap = self.client["features"]["upscale.swap"]
        self.assertEqual(7, len(swap["symbols"]))
        self.assertEqual(23, len(swap["constants"]))
        self.assertNotIn("upscale/client.DeclareUse", swap["symbols"])

    def test_the_server_composition_has_no_world_faces(self):
        doc = merged(ROOT / "sigdb/symbols/server.json")
        self.assertNotIn(FEATURE, doc.get("features", {}))


class WorldFacesSignatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.clients = clients()
        cls.results = {}

    def resolved(self, build, image, doc=None):
        if doc is not None:
            return Resolver(image, doc).run()
        if build not in self.results:
            self.results[build] = Resolver(image, merged(ROOT / "sigdb/symbols/client.json")).run()
        return self.results[build]

    def each(self):
        if not self.clients:
            self.skipTest("no client copy: set KILN_WORLD_FACES_CLIENT_EXES")
        yield from self.clients

    def test_resolves_on_every_measured_client(self):
        for build, image in self.each():
            sha, use_call, declare, flush, advance, record = BUILDS[build]
            syms, consts, features = self.resolved(build, image)
            with self.subTest(build=build):
                self.assertTrue(features[FEATURE])
                self.assertTrue(features["upscale.swap"])
                self.assertEqual(record, syms["upscale/client.PassRecord"]["rva"])
                self.assertEqual(use_call, syms["upscale/client.FsrDepthUseCall"]["rva"])
                self.assertEqual(declare, syms["upscale/client.DeclareUse"]["rva"])
                self.assertEqual(flush, syms["upscale/client.DlssFlushMask"]["rva"])
                self.assertEqual(advance, syms["upscale/client.DlssChunkAdvance"]["rva"])
                for name, value in CONSTANTS.items():
                    self.assertEqual(value, consts[name]["value"], name)

    def test_the_depth_use_is_a_call_of_declare_use_with_the_depth_handle(self):
        for build, image in self.each():
            sha, use_call, declare, *_ = BUILDS[build]
            img = image.img
            with self.subTest(build=build):
                self.assertEqual(0xE8, img[use_call])
                self.assertEqual(declare, use_call + 5 + struct.unpack_from("<i", img, use_call + 1)[0])
                # rdx = rsp+0x70 (the depth handle's copy), rcx = r12 (the pass context), r8b = the kind
                block = bytes(img[use_call - 78:use_call])
                self.assertIn(bytes.fromhex("48 8D 54 24 70"), block)
                self.assertIn(bytes.fromhex("49 8B CC"), block)
                self.assertIn(bytes.fromhex("41 B0 07"), block)
                # DeclareUse(ctx, handle, u8 kind, const u64* use): its r9 goes on as a pointer
                self.assertEqual(bytes.fromhex("49 8B D9"), bytes(img[declare + 0x1A:declare + 0x1D]))

    def test_losing_a_definition_holds_only_the_feature(self):
        builds = [c for c in self.each()]
        build, image = next(((b, i) for b, i in builds if b == 26430625), builds[0])
        full = self.resolved(build, image)[2]
        for name in OWN:
            doc = copy.deepcopy(merged(ROOT / "sigdb/symbols/client.json"))
            del doc["symbols"][name]
            features = self.resolved(build, image, doc)[2]
            changed = {f for f in full if full[f] != features.get(f)}
            with self.subTest(lost=name):
                self.assertEqual({FEATURE}, changed)


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: MIT
"""Static-only checks for the home restoration boundary (Living Legends #51).

Set KILN_LVF_SERVER_EXE and KILN_LVF_CLIENT_EXE to the measured binaries.
No game executable is launched. A changed boundary must lower only routines.keep_home.
"""
import copy
import json
import os
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from peimg import Image
from sides import compose
from sigdb_check import Resolver

ROOT = Path(__file__).resolve().parents[3]


def _routines_doc(side):
    for name, doc, _src in compose(side, ROOT / "sigdb" / "symbols"):
        if name == "routines.json":
            return doc
    raise AssertionError(f"routines.json missing from composed {side} definitions")


class KeepHomeDefinitions(unittest.TestCase):
    def test_the_optional_feature_requires_the_adoption_boundary_and_saved_record(self):
        for side in ("server", "client"):
            with self.subTest(side=side):
                doc = _routines_doc(side)
                keep = doc["features"]["routines.keep_home"]
                for name in ("routines/BaseAdoption", "@routines/AdoptionCall", "@routines/SavedRecord"):
                    self.assertIn(name, keep["symbols"])
                    self.assertNotIn(name, doc["features"]["routines.decisions"]["symbols"])
                self.assertEqual(2, doc["constants"]["routines/ctx.saved"]["min_votes"])
                self.assertEqual([{"name": "ctx", "type": "ptr"}], doc["sigs"]["routines/BaseAdoption"]["args"])


class KeepHomeBinaries(unittest.TestCase):
    def test_both_measured_builds_and_changed_boundary(self):
        cases = (
            ("server", 0x1f55f0, 0x1f7968, 0x1f58bf, 0x1f35fe),
            ("client", 0x458e90, 0x45ca08, 0x45915f, 0x4568ce),
        )
        for side, adoption, worker_call, compare, reset_tracker in cases:
            with self.subTest(side=side):
                exe = os.environ.get(f"KILN_LVF_{side.upper()}_EXE")
                if not exe:
                    self.skipTest(f"set KILN_LVF_{side.upper()}_EXE to the measured binary")
                img = Image(exe)
                doc = _routines_doc(side)
                syms, consts, features = Resolver(img, doc).run()
                self.assertTrue(features["routines.decisions"])
                self.assertTrue(features["routines.keep_home"])
                self.assertEqual(adoption, syms["routines/BaseAdoption"]["rva"])
                self.assertEqual(0x1e0, consts["routines/ctx.saved"]["value"])
                self.assertEqual(0x208, consts["routines/ctx.savedTracker"]["value"])
                self.assertEqual(0xe8, img.img[worker_call])
                self.assertEqual(adoption, worker_call + 5 + struct.unpack_from("<i", img.img, worker_call + 1)[0])
                self.assertEqual(bytes.fromhex("44 0f 2f 05"), bytes(img.img[compare:compare + 4]))
                limit = compare + 8 + struct.unpack_from("<i", img.img, compare + 4)[0]
                self.assertEqual(22500.0, struct.unpack_from("<f", img.img, limit)[0])
                self.assertEqual(bytes.fromhex("48 8b 8f 08 02 00 00"), bytes(img.img[reset_tracker:reset_tracker + 7]))
                changed = copy.deepcopy(doc)
                changed["symbols"]["@routines/AdoptionCall"]["find"][0]["pattern"] = "00 " * 40
                _, _, off = Resolver(img, changed).run()
                self.assertFalse(off["routines.keep_home"])
                self.assertTrue(off["routines.decisions"])


if __name__ == "__main__":
    unittest.main()

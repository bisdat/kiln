# SPDX-License-Identifier: MIT
"""Read-only static checks for ItemDetail tooltip lines (kiln#219, client 27093864).

Checks sigdb definitions in sigdb/symbols/client.d/equip-tooltips.json and, when KILN_CHECKED_CLIENT_EXE is set
to enshrouded.exe 27093864, verifies @ui/DetailMode.fields captures 0x180 (not 0x58) and ItemDetail compact-mode
branching skips DetailAfterStats/DetailContentEnd directly to DetailLinesAppend with r15 zeroed.
"""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from peimg import Image  # noqa: E402
from sigdb_check import HOLE, Resolver  # noqa: E402
from test_client_checked_values import load_doc  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
FRAGMENT = ROOT / "sigdb/symbols/client.d/equip-tooltips.json"
ENV = "KILN_CHECKED_CLIENT_EXE"
SHA_27093864 = "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33"


class TooltipDefinitions(unittest.TestCase):
    def test_feature_includes_compact_mode_and_append_site(self):
        doc = json.loads(FRAGMENT.read_text())
        feat = doc["features"]["ui.tooltip.lines"]
        for sym in ("ui/DetailLinesAppend", "@ui/DetailMode.fields", "@ui/DetailCompact.fields"):
            self.assertIn(sym, feat["symbols"])
        for const in ("ui/detail.mode", "ui/detail.compact"):
            self.assertIn(const, feat["constants"])

    def test_detail_mode_captures_32bit_mode_offset(self):
        doc = json.loads(FRAGMENT.read_text())
        finds = doc["symbols"]["@ui/DetailMode.fields"]["find"]
        holes = [(h.group(1), h.group(2)) for f in finds for h in HOLE.finditer(f["pattern"])]
        self.assertIn(("ui/detail.mode", "d32"), holes)
        self.assertNotIn(("ui/detail.mode", "d8"), holes)


@unittest.skipUnless(os.environ.get(ENV), f"set {ENV} to a read-only copy of enshrouded.exe")
class TooltipClient27093864(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        exe = Path(os.environ[ENV])
        cls.sha = hashlib.sha256(exe.read_bytes()).hexdigest()
        if cls.sha != SHA_27093864:
            raise unittest.SkipTest(f"{exe} is not client 27093864 ({SHA_27093864[:8]})")
        cls.image = Image(str(exe))
        cls.syms, cls.consts, cls.feats = Resolver(cls.image, load_doc()).run()

    def test_detail_mode_and_compact_resolve_accurately(self):
        self.assertTrue(self.feats["ui.tooltip.lines"])
        self.assertEqual(0x180, self.consts["ui/detail.mode"]["value"])
        self.assertEqual(0xBC, self.consts["ui/detail.compact"]["value"])
        self.assertEqual(0xC1D8E3, self.syms["ui/DetailAfterStats"]["rva"])
        self.assertEqual(0xC1DF40, self.syms["ui/DetailContentEnd"]["rva"])
        self.assertEqual(0xC1E125, self.syms["ui/DetailLinesAppend"]["rva"])

    def test_compact_branch_skips_h1_and_h2_and_zeroes_r15_before_append(self):
        # 0xc1d38b: cmp dword ptr [rbp+0x1978], 0; ... je 0xc1d5ab -> compact != 0 jumps at 0xc1d5a6 past H2/H1 to 0xc1df55
        self.assertEqual(bytes.fromhex("83 BD 78 19 00 00 00"), self.image.img[0xC1D38B:0xC1D392])
        rel_je = struct.unpack_from("<i", self.image.img, 0xC1D39D)[0]
        self.assertEqual(0xC1D5AB, 0xC1D3A1 + rel_je)
        rel_jmp = struct.unpack_from("<i", self.image.img, 0xC1D5A7)[0]
        self.assertEqual(0xC1DF55, 0xC1D5AB + rel_jmp)
        self.assertGreater(0xC1DF55, self.syms["ui/DetailContentEnd"]["rva"])
        # compact == 0 reaches H2 (0xC1D8E3) then H1 (0xC1DF40), and mode_ptr (0x180) is nullable (test rax,rax; je -> r13d=0)
        self.assertLess(self.syms["ui/ItemDetail"]["rva"], 0xC1CD11)
        self.assertLess(0xC1D5AB, self.syms["ui/DetailAfterStats"]["rva"])
        self.assertEqual(bytes.fromhex("48 8B 86 80 01 00 00"), self.image.img[0xC1CD18:0xC1CD1F])
        self.assertEqual(bytes.fromhex("48 85 C0 74 05 44 8B 28 EB 03 45 8B EE"), self.image.img[0xC1CD2C:0xC1CD39])
        # 0xc1e11c: xor r15d, r15d immediately before DetailLinesAppend 0xc1e125
        self.assertEqual(bytes.fromhex("45 33 FF 41 BD 01 00 00 00"), self.image.img[0xC1E11C:0xC1E125])


if __name__ == "__main__":
    unittest.main()

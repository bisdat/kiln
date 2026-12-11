#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Qualify kiln.combat.release's sigdb (combat.release, Combat.OnRelease) on explicit, read-only executable copies.

    python3 -I native/services/combat/tests/release_sigdb_test.py --exe <enshrouded_server.exe> [--exe <enshrouded.exe>]
    KILN_SERVER_EXE=<exe> KILN_CLIENT_EXE=<exe> python3 -I native/services/combat/tests/release_sigdb_test.py

Each exe must be one of the pinned builds below (server 27235125, client 27234833); without any exe the run is skipped
(exit 0, says so). Per exe: the feature resolves, both mid sites and the probes match once at their addresses, the
constants are the frame slot and the spawn parameters' fields, the registers the links read are the ones the game has
there (rdi, rbx and r12 are not written between their source and the sites), no branch lands inside the bytes a link
replaces, and a changed register or field turns combat.release off (mutations of an in-memory image; nothing is
launched or written). Requires Capstone (tools/sigport's).
"""
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import sys
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))

from peimg import Image  # noqa: E402
from sides import merged  # noqa: E402
from sigdb_check import Resolver  # noqa: E402

FEATURE = "combat.release"
FILE = ROOT / "sigdb" / "symbols" / "server.d" / "combat-release.json"
# sha256 -> (label, items/ActorSpawnUpdate, combat/ReleaseCount, combat/ReleaseSpawn, spawn/ActorSpawnEntity)
PINNED = {
    "41bef0566eefafc2c40e44d40d3c95249c718958f11a4677980a063e9fa35ea3": ("server 27235125", 0x46310, 0x471DC, 0x47292, 0x431C0),
    "598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6": ("client 27234833", 0x22A710, 0x22B5DC, 0x22B692, 0x2275C0),
}
CONSTANTS = {"combat/release.actor": 0x390, "combat/release.params_consume": 0xE0, "combat/release.params_rot": 0x30,
             "combat/release.params_velocity": 0x80}
LINK_BYTES = 14  # the most a kiln.hooks mid link replaces (an absolute jump when no near trampoline is found)


def changed(image, at, old, new):
    raw = bytearray(image.img)
    assert bytes(raw[at:at + len(old)]) == old, (hex(at), bytes(raw[at:at + len(old)]).hex(), old.hex())
    raw[at:at + len(new)] = new
    out = copy.copy(image)
    out.img = bytes(raw)
    return out


def disasm(image, start, end):
    import capstone
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    return list(md.disasm(image.img[start:end], start))


def writes(ins, reg_names):
    _, written = ins.regs_access()
    names = {ins.reg_name(r) for r in written}
    return names & reg_names


def cases(path, label, fn, count_site, spawn_site, spawn_fn):
    class ReleaseSigdbTest(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.image = Image(path)
            side = "server" if "server" in label else "client"
            cls.doc = merged(ROOT / "sigdb" / "symbols" / f"{side}.json")
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()

        def test_feature_and_sites(self):
            self.assertTrue(self.features.get(FEATURE), f"{label}: {FEATURE} off")
            for name, rva in (("items/ActorSpawnUpdate", fn), ("combat/ReleaseCount", count_site),
                              ("combat/ReleaseSpawn", spawn_site), ("spawn/ActorSpawnEntity", spawn_fn)):
                with self.subTest(symbol=name):
                    r = self.symbols.get(name, {})
                    self.assertTrue(r.get("ok"), f"{label} {name}: {r}")
                    self.assertEqual(r["rva"], rva, f"{label} {name}")
            for probe in ("@combat/ReleaseActor", "@combat/ReleaseParams"):
                self.assertTrue(self.symbols.get(probe, {}).get("ok"), f"{label} {probe}")

        def test_constants(self):
            own = json.loads(FILE.read_text())
            for name, value in CONSTANTS.items():
                with self.subTest(constant=name):
                    r = self.constants.get(name, {})
                    self.assertTrue(r.get("ok"), f"{label} {name}: {r}")
                    self.assertEqual(r["value"], value, f"{label} {name}")
                    self.assertNotIn("value", own["constants"][name], f"{name}: a fixed value, not a capture")

        def test_patterns_match_once(self):
            # each pattern of this fragment matches exactly once in its scope (sigdb_check refuses more than one match)
            own = json.loads(FILE.read_text())
            fragment = {"symbols": own["symbols"], "constants": own["constants"], "features": {}}
            base = {k: v for k, v in self.doc.items()}
            for key in ("symbols", "constants"):
                base[key] = {**self.doc[key], **fragment[key]}
            symbols, _, _ = Resolver(self.image, base).run()
            for name in own["symbols"]:
                with self.subTest(symbol=name):
                    r = symbols.get(name, {})
                    self.assertTrue(r.get("ok"), f"{label} {name}: {r}")
                    self.assertNotIn("matches", str(r.get("error", "")), f"{label} {name}: {r}")

        def test_count_site_shape(self):
            ins = disasm(self.image, count_site - 5, count_site + 16)
            self.assertEqual(ins[0].mnemonic, "call", f"{label}: the count site follows RollCount's call")
            self.assertEqual((ins[1].mnemonic, ins[1].op_str), ("xor", "dil, dil"))
            self.assertEqual((ins[2].mnemonic, ins[2].op_str), ("test", "eax, eax"))
            ins = disasm(self.image, spawn_site, spawn_site + 5)
            self.assertEqual(ins[0].mnemonic, "call")
            self.assertEqual(int(ins[0].op_str, 16), spawn_fn, f"{label}: the spawn site calls spawn/ActorSpawnEntity")

        def test_registers_hold_from_source_to_site(self):
            # rdi = the sub-sequence (mov rdi, rax after its lookup), rbx = the event's data, r12 = the iterator: none of
            # them is written again before the count site, and rbx and r12 not before the spawn site
            branch = self.image.img.find(bytes.fromhex("48634b04488bf885c97505498bdd"), fn, count_site)
            self.assertGreater(branch, 0)
            body = disasm(self.image, branch, count_site)
            mov_rdi = next(i for i in body if (i.mnemonic, i.op_str) == ("mov", "rdi, rax"))
            for i in body:
                if i.address <= mov_rdi.address:
                    continue
                self.assertFalse(writes(i, {"rdi", "edi", "dil", "r12", "r12d"}), f"{label}: {i.address:#x} {i.mnemonic} {i.op_str}")
            last_rbx = max(i.address for i in body if writes(i, {"rbx", "ebx"}))
            between = [i for i in body if i.address > last_rbx]
            self.assertTrue(between, f"{label}: rbx is set before the count site")
            for i in disasm(self.image, count_site, spawn_site):
                self.assertFalse(writes(i, {"rbx", "ebx", "r12", "r12d"}), f"{label}: {i.address:#x} {i.mnemonic} {i.op_str}")

        def test_no_branch_into_a_link(self):
            body = disasm(self.image, fn, fn + 8192)
            for name, at in (("combat/ReleaseCount", count_site), ("combat/ReleaseSpawn", spawn_site)):
                n = 0
                for i in disasm(self.image, at, at + 32):
                    n += i.size
                    if n >= LINK_BYTES:
                        break
                for i in body:
                    if i.mnemonic.startswith("j") and i.op_str.startswith("0x"):
                        target = int(i.op_str, 16)
                        with self.subTest(site=name, branch=hex(i.address)):
                            self.assertFalse(at < target < at + n, f"{label} {name}: branch to {target:#x} inside {at:#x}+{n}")

        def off_after(self, at, old, new):
            _, _, features = Resolver(changed(self.image, at, old, new), self.doc).run()
            self.assertFalse(features.get(FEATURE), f"{label}: still on after {old.hex()} -> {new.hex()} at {at:#x}")

        def test_subsequence_register_changed(self):
            # mov rdi, rax -> mov rsi, rax: rdi would not be the sub-sequence
            at = self.image.img.find(bytes.fromhex("48634b04488bf885c97505498bdd"), fn, count_site) + 4
            self.off_after(at, bytes.fromhex("488bf8"), bytes.fromhex("488bf0"))

        def test_iterator_register_changed(self):
            # mov rcx, r12 before the spawn call -> mov rcx, r13
            self.off_after(spawn_site - 16, bytes.fromhex("498bcc"), bytes.fromhex("498bcd"))

        def test_count_register_changed(self):
            # test eax, eax after the roll -> test ecx, ecx: the count would not be in eax
            self.off_after(count_site + 3, bytes.fromhex("85c0"), bytes.fromhex("85c9"))

        def test_params_register_changed(self):
            # cmp [r14+consume], dil -> cmp [r15+consume], dil: the params' consume byte would not be read off r14
            at = self.image.img.find(bytes.fromhex("4138be"), spawn_fn, spawn_fn + 0x400)
            self.assertGreater(at, 0)
            self.off_after(at, bytes.fromhex("4138be"), bytes.fromhex("4138bf"))

        def test_velocity_read_after_the_rotation(self):
            # the launch velocity (+0x80, 3 floats) is read right after the rotation and turned by it: movsd xmm1, [r14 +
            # velocity]; its z at +8; then v' = v + 2 q x (q x v + w v) with q at params_rot
            at = self.image.img.find(bytes.fromhex("f2410f108e80000000"), spawn_fn, spawn_fn + 16000)
            self.assertGreater(at, 0, f"{label}: the velocity read")
            ins = disasm(self.image, at, at + 0x80)
            ops = [(i.mnemonic, i.op_str) for i in ins]
            self.assertEqual(ops[0], ("movsd", "xmm1, qword ptr [r14 + 0x80]"))
            self.assertIn(("movss", "xmm11, dword ptr [r14 + 0x88]"), ops, f"{label}: the velocity's z")
            # the same pattern turned to another register: the velocity would not be read off the params
            self.off_after(at, bytes.fromhex("f2410f108e"), bytes.fromhex("f2410f108f"))

    ReleaseSigdbTest.__name__ = ReleaseSigdbTest.__qualname__ = "ReleaseSigdb_" + label.replace(" ", "_")
    return ReleaseSigdbTest


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", action="append", default=[], type=Path, help="a pinned server or client exe (read only)")
    args, _ = ap.parse_known_args()
    exes = list(args.exe) or [Path(p) for p in (os.environ.get("KILN_SERVER_EXE"), os.environ.get("KILN_CLIENT_EXE")) if p]
    if not exes:
        print("release_sigdb_test: skipped (no --exe, no KILN_SERVER_EXE / KILN_CLIENT_EXE)")
        return
    suite = unittest.TestSuite()
    for path in exes:
        with path.open("rb") as stream:
            sha = hashlib.file_digest(stream, "sha256").hexdigest()
        if sha not in PINNED:
            ap.error(f"{path}: not a pinned build (sha256 {sha})")
        suite.addTests(unittest.defaultTestLoader.loadTestsFromTestCase(cases(path, *PINNED[sha])))
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    sys.exit(0 if result.wasSuccessful() else 1)


if __name__ == "__main__":
    main()

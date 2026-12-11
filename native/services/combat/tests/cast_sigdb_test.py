#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Qualify kiln.combat.cast's sigdb (combat.cast, combat.cast_release; Spells.OnCastStart / OnCastReady / OnCast) on
explicit, read-only executable copies.

    python3 -I native/services/combat/tests/cast_sigdb_test.py --exe <enshrouded_server.exe> [--exe <enshrouded.exe>]
    KILN_SERVER_EXE=<exe> KILN_CLIENT_EXE=<exe> python3 -I native/services/combat/tests/cast_sigdb_test.py

Each exe must be one of the pinned builds below (server 27235125, client 27234833); without any exe the run is skipped
(exit 0, says so). Per exe: both features resolve; the sites and probes match once at their addresses; the constants
are the state machine's parameters slot and the spawner's frame slots; the state site is the join every branch of the
state machine reaches with the new state in al (the code before it writes al on every path, r12 is never written in
the function, its one caller is the ranged weapon update); the count site follows RollCount's call; no branch lands
inside the bytes a link replaces; and a changed register or instruction turns the feature off (mutations of an
in-memory image; nothing is launched or written). Requires Capstone (tools/sigport's).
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

FILE = ROOT / "sigdb" / "symbols" / "server.d" / "combat-cast.json"
# sha256 -> (label, the state machine, its join (combat/CastState), its one caller's call, items/ActorSpawnUpdate,
#            combat/CastImpactCount, the SpawnImpact branch's spawn call)
PINNED = {
    "41bef0566eefafc2c40e44d40d3c95249c718958f11a4677980a063e9fa35ea3": ("server 27235125", 0x214870, 0x21499E, 0xD9B75, 0x46310, 0x46AC9, 0x47045),
    "598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6": ("client 27234833", 0x47E840, 0x47E96E, 0x2EF225, 0x22A710, 0x22AEC9, 0x22B445),
}
CONSTANTS = {"combat/cast.sm_params": 0x18, "combat/cast.actor": 0x390, "combat/cast.iter": 0x660, "combat/cast.pay_actor": 8}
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
    return {ins.reg_name(r) for r in written} & reg_names


def cases(path, label, machine, join, caller, spawner, count_site, impact_spawn):
    class CastSigdbTest(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.image = Image(path)
            side = "server" if "server" in label else "client"
            cls.doc = merged(ROOT / "sigdb" / "symbols" / f"{side}.json")
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()

        def test_features_and_sites(self):
            for feature in ("combat.cast", "combat.cast_release", "combat.cast_refund"):
                self.assertTrue(self.features.get(feature), f"{label}: {feature} off")
            for name, rva in (("combat/CastState", join), ("combat/CastImpactCount", count_site),
                              ("items/ActorSpawnUpdate", spawner)):
                with self.subTest(symbol=name):
                    r = self.symbols.get(name, {})
                    self.assertTrue(r.get("ok"), f"{label} {name}: {r}")
                    self.assertEqual(r["rva"], rva, f"{label} {name}")
            for probe in ("@combat/CastImpactActor", "@combat/CastImpactIter", "@combat/CastPayActor"):
                self.assertTrue(self.symbols.get(probe, {}).get("ok"), f"{label} {probe}")

        def test_constants(self):
            own = json.loads(FILE.read_text())
            for name, value in CONSTANTS.items():
                with self.subTest(constant=name):
                    r = self.constants.get(name, {})
                    self.assertTrue(r.get("ok"), f"{label} {name}: {r}")
                    self.assertEqual(r["value"], value, f"{label} {name}")
                    self.assertNotIn("value", own["constants"][name], f"{name}: a capture, not a fixed value")

        def test_join_shape(self):
            ins = disasm(self.image, join, join + 11)
            self.assertEqual((ins[0].mnemonic, ins[0].op_str), ("movzx", "ecx, byte ptr [rsi]"))
            self.assertEqual((ins[1].mnemonic, ins[1].op_str), ("cmp", "al, cl"))
            self.assertEqual(ins[2].mnemonic, "je")
            # the function's prologue saves exactly rbx, rbp, rsi, rdi and r14 and moves its arguments: rcx -> rsi,
            # rdx -> rdi, r8 -> r14, r9 -> rbx (the state machine, the input, the new parameters, now)
            head = [(i.mnemonic, i.op_str) for i in disasm(self.image, machine, machine + 0x26)]
            for want in (("mov", "rbx, r9"), ("mov", "r14, r8"), ("mov", "rdi, rdx"), ("mov", "rsi, rcx")):
                self.assertIn(want, head, f"{label}: prologue")

        def test_r12_untouched_in_the_machine(self):
            # r12 at the join is the caller's: no instruction of the function (up to its ret) writes it, and its callees
            # preserve it (Win64 callee-saved)
            body = disasm(self.image, machine, join)
            for i in body:
                self.assertFalse(writes(i, {"r12", "r12d", "r12w", "r12b"}), f"{label}: {i.address:#x} {i.mnemonic} {i.op_str}")
            for reg in ("rsi", "esi", "rdi", "edi", "r14", "r14d", "rbx", "ebx"):
                late = [i for i in body if i.address > machine + 0x26 and writes(i, {reg})]
                self.assertFalse(late, f"{label}: {reg} written after the prologue: {[hex(i.address) for i in late]}")

        def test_one_caller_with_r12_the_row_accessor(self):
            import struct
            img = self.image.img
            calls = []
            i = img.find(b"\xe8")
            text_end = len(img)
            while 0 <= i < text_end - 5:
                if i + 5 + struct.unpack_from("<i", img, i + 1)[0] == machine:
                    calls.append(i)
                i = img.find(b"\xe8", i + 1)
            self.assertEqual(calls, [caller], f"{label}: callers of the state machine")
            # r12 is the update's row accessor at the call: ProgramTime(r12) runs between it and the call, and nothing
            # writes r12 in between
            window = disasm(self.image, caller - 0x80, caller)
            uses = [x for x in window if (x.mnemonic, x.op_str) == ("mov", "rcx, r12")]
            self.assertTrue(uses, f"{label}: the update passes r12 to its own calls before the state machine")
            for x in window:
                if x.address > uses[-1].address:
                    self.assertFalse(writes(x, {"r12", "r12d"}), f"{label}: {x.address:#x} {x.mnemonic} {x.op_str}")

        def test_count_site_shape(self):
            ins = disasm(self.image, count_site - 5, count_site + 16)
            self.assertEqual(ins[0].mnemonic, "call", f"{label}: the count site follows RollCount's call")
            self.assertEqual(ins[1].mnemonic, "mov")
            self.assertTrue(ins[1].op_str.startswith("r10, qword ptr [rbp + "), ins[1].op_str)
            self.assertEqual((ins[2].mnemonic, ins[2].op_str), ("mov", "r15d, eax"))
            ins = disasm(self.image, impact_spawn, impact_spawn + 5)
            self.assertEqual(ins[0].mnemonic, "call")

        def test_no_branch_into_a_link(self):
            for name, at, fn, size in (("combat/CastState", join, machine, join - machine + 0x100),
                                       ("combat/CastImpactCount", count_site, spawner, 0x1200)):
                n = 0
                for i in disasm(self.image, at, at + 32):
                    n += i.size
                    if n >= LINK_BYTES:
                        break
                for i in disasm(self.image, fn, fn + size):
                    if i.mnemonic.startswith("j") and i.op_str.startswith("0x"):
                        target = int(i.op_str, 16)
                        with self.subTest(site=name, branch=hex(i.address)):
                            # the join itself is a branch target (the link starts there): only targets strictly inside
                            self.assertFalse(at < target < at + n, f"{label} {name}: branch to {target:#x} inside {at:#x}+{n}")

        def off_after(self, feature, at, old, new):
            _, _, features = Resolver(changed(self.image, at, old, new), self.doc).run()
            self.assertFalse(features.get(feature), f"{label}: {feature} still on after {old.hex()} -> {new.hex()} at {at:#x}")

        def test_state_register_changed(self):
            # cmp al, cl -> cmp dl, cl: the new state would not be in al
            self.off_after("combat.cast", join + 3, bytes.fromhex("3ac1"), bytes.fromhex("3ad1"))

        def test_machine_register_changed(self):
            # movzx ecx, byte [rsi] -> movzx ecx, byte [rdi]: the machine would not be rsi
            self.off_after("combat.cast", join, bytes.fromhex("0fb60e"), bytes.fromhex("0fb60f"))

        def test_count_register_changed(self):
            # mov r15d, eax -> mov r15d, ecx: the count would not be in eax
            self.off_after("combat.cast_release", count_site + 7, bytes.fromhex("448bf8"), bytes.fromhex("448bf9"))

        def test_iterator_slot_changed(self):
            # the branch's spawn loads rcx from another register: the iterator slot is not the frame's
            at = impact_spawn - 19
            self.off_after("combat.cast_release", at, bytes.fromhex("488b8d"), bytes.fromhex("488b8c"))

        def pay_site(self):
            at = self.image.img.find(bytes.fromhex("4c8b4d08498b0cd8813937095c4e75"))
            self.assertGreater(at, 0, f"{label}: actor_pay_usage_cost's cost loop")
            return at

        def test_payer_has_one_caller_that_reads_no_result(self):
            import struct
            img = self.image.img
            payer = self.symbols["combat/CostPay"]["rva"]
            calls = []
            i = img.find(b"\xe8")
            while 0 <= i < len(img) - 5:
                if i + 5 + struct.unpack_from("<i", img, i + 1)[0] == payer:
                    calls.append(i)
                i = img.find(b"\xe8", i + 1)
            self.assertEqual(len(calls), 1, f"{label}: callers of the payer {[hex(c) for c in calls]}")
            call = calls[0]
            self.assertGreater(call, self.pay_site(), f"{label}: the call is the cost loop's")
            # after it the loop reloads its registers and goes on: rax (the payer's result) is never read
            after = disasm(self.image, call + 5, call + 0x20)
            for x in after[:4]:
                regs_read, _ = x.regs_access()
                self.assertNotIn("rax", {x.reg_name(r) for r in regs_read}, f"{label}: {x.address:#x} {x.mnemonic} {x.op_str}")
                self.assertNotIn("eax", {x.reg_name(r) for r in regs_read}, f"{label}: {x.address:#x} {x.mnemonic} {x.op_str}")
            # r8 (the payer's third argument) is rbp, the iterator the Actor is loaded from
            setup = [(x.mnemonic, x.op_str) for x in disasm(self.image, call - 0x1b, call)]
            self.assertIn(("lea", "r8, [rbp]"), setup, f"{label}: the payer's iterator")
            self.assertIn(("mov", "r9, qword ptr [rbp + 8]"), [(x.mnemonic, x.op_str) for x in disasm(self.image, self.pay_site(), self.pay_site() + 4)])

        def test_pay_actor_slot_changed(self):
            # mov r9, [rbp + 8] -> mov r9, [rsi + 8]: the Actor would not be the iterator's slot
            self.off_after("combat.cast_refund", self.pay_site(), bytes.fromhex("4c8b4d"), bytes.fromhex("4c8b4e"))

    CastSigdbTest.__name__ = CastSigdbTest.__qualname__ = "CastSigdb_" + label.replace(" ", "_")
    return CastSigdbTest


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", action="append", default=[], type=Path, help="a pinned server or client exe (read only)")
    args, _ = ap.parse_known_args()
    exes = list(args.exe) or [Path(p) for p in (os.environ.get("KILN_SERVER_EXE"), os.environ.get("KILN_CLIENT_EXE")) if p]
    if not exes:
        print("cast_sigdb_test: skipped (no --exe, no KILN_SERVER_EXE / KILN_CLIENT_EXE)")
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

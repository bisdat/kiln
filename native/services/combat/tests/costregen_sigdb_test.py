#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Qualify kiln.combat.resources' sigdb (combat.cost, combat.regen_rate) on explicit, read-only executable copies.

    python3 -I native/services/combat/tests/costregen_sigdb_test.py --exe <enshrouded_server.exe> [--exe <enshrouded.exe>]
    KILN_SERVER_EXE=<exe> KILN_CLIENT_EXE=<exe> python3 -I native/services/combat/tests/costregen_sigdb_test.py

Each exe must be one of the pinned builds below (server 27235125, client 27234833); without any, the test says so and
passes (nothing to qualify). Checks every site, symbol and constant at its pinned value, that each name matches once,
that a 14-byte patch at either mid site covers no branch target, the register flow the cost link relies on (the
payer's program context and cost item stay in rdi and r12 across its five reads, which the reader saves at fixed
slots), and that a changed register or prologue turns only the affected feature off (mutations of an in-memory image;
nothing is launched or written). Requires Capstone (tools/sigport).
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

FILE = ROOT / "sigdb" / "symbols" / "server.d" / "combat-costregen.json"
NAMES = ("combat/CostReader", "combat/CostResult", "combat/CostPay", "combat/CostPayFirst", "combat/CostPayLast",
         "combat/RegenRamp", "combat/RegenRate", "combat/RegenStaminaProgram", "combat/RegenManaProgram",
         "combat/RegenBodyHeatProgram", "combat/RegenRetHealth", "combat/RegenRetStamina", "combat/RegenRetMana",
         "combat/RegenRetBodyHeat")
# sha256 -> (side, label, rva of each name in NAMES)
PINNED = {
    "41bef0566eefafc2c40e44d40d3c95249c718958f11a4677980a063e9fa35ea3":
        ("server", "server 27235125", (0x1BDB10, 0x1BE0BB, 0x41B30, 0x41CEB, 0x41D6A, 0x545D0, 0x5476E, 0x5B930, 0x594D0,
                                       0x55640, 0x584E1, 0x5C063, 0x59A32, 0x55A62)),
    "598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6":
        ("client", "client 27234833", (0x41F8E0, 0x41FE8B, 0x225F30, 0x2260EB, 0x22616A, 0x238F50, 0x2390EE, 0x240220,
                                       0x23DDC0, 0x239F50, 0x23CDD1, 0x240953, 0x23E322, 0x23A372)),
}
CONSTANTS = {"combat/cost.config_home": 0x20, "combat/cost.rbp": 0xD1, "combat/cost.frame": 0xA0, "combat/cost.config": 0x77,
             "combat/cost.ctx": 0x7F, "combat/cost.ctx_stamina": 0x8, "combat/cost.ctx_mana": 0x10, "combat/cost.value": 0x8,
             "combat/cost.item_id": 0x8, "combat/cost.pushes": 0x28, "combat/cost.saved_rdi": 0x10,
             "combat/cost.saved_r12": 0x18, "combat/cost.id_stamina": 0x727D7F78, "combat/cost.id_mana": 0xAF236ECE,
             "combat/cost.id_fuel": 0xC8492400, "combat/cost.id_fuel_charges": 0xE99AAFF8,
             "combat/cost.id_special": 0x2DE5F1F5, "combat/regen.frame": 0x40, "combat/regen.pushes": 0x18}


def changed(image, at, old, new):
    raw = bytearray(image.img)
    assert bytes(raw[at:at + len(old)]) == old, (hex(at), bytes(raw[at:at + len(old)]).hex(), old.hex())
    raw[at:at + len(new)] = new
    out = copy.copy(image)
    out.img = bytes(raw)
    va, vsz = out.sections[".text"]
    out.text = out.img[va:va + vsz]
    return out


def cases(path, side, label, want):
    import capstone
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True

    class CostRegenSigdbTest(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.image = Image(path)
            cls.doc = merged(ROOT / "sigdb" / "symbols" / f"{side}.json")
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()

        def at(self, name):
            return want[NAMES.index(name)]

        def insns(self, lo, hi):
            return list(md.disasm(self.image.img[lo:hi], lo))

        def test_features_on(self):
            for f in ("combat.cost", "combat.regen_rate", "combat.regen"):
                self.assertTrue(self.features.get(f), f"{label}: {f} off")

        def test_names(self):
            for name, rva in zip(NAMES, want):
                with self.subTest(symbol=name):
                    r = self.symbols.get(name, {})
                    self.assertTrue(r.get("ok"), f"{label} {name}: {r}")
                    self.assertEqual(r["rva"], rva, f"{label} {name}")
            self.assertTrue(self.symbols.get("@combat/CostReader.slots", {}).get("ok"))

        def test_constants(self):
            for name, value in CONSTANTS.items():
                with self.subTest(constant=name):
                    r = self.constants.get(name, {})
                    self.assertTrue(r.get("ok"), f"{label} {name}: {r}")
                    self.assertEqual(r["value"], value, f"{label} {name}")
            # what the service derives: the reader's entry rsp from rbp, and the two argument homes above it
            entry = CONSTANTS["combat/cost.pushes"] - (CONSTANTS["combat/cost.rbp"] - 0x100)
            self.assertEqual(CONSTANTS["combat/cost.config"], entry + CONSTANTS["combat/cost.config_home"])
            self.assertEqual(CONSTANTS["combat/cost.ctx"], CONSTANTS["combat/cost.config"] + 8)

        def test_reader_prologue_saves(self):
            # the pushes the fixed constants describe: rbp, rdi, r12, r14, r15 (rdi second, r12 third)
            fn = self.at("combat/CostReader")
            pushes = [i.op_str for i in self.insns(fn, fn + 0x20) if i.mnemonic == "push"]
            self.assertEqual(pushes, ["rbp", "rdi", "r12", "r14", "r15"])
            # the reader never stores to the slots it saved them in, nor to the two argument homes (rbp-relative)
            body = self.insns(fn, self.at("combat/CostResult"))
            for i in body:
                if i.mnemonic.startswith("mov") and "rbp +" in i.op_str and i.op_str.startswith(("dword ptr [rbp", "qword ptr [rbp")):
                    disp = int(i.op_str.split("rbp + ")[1].split("]")[0], 16)
                    self.assertNotIn(disp, (0x77, 0x7F, 0x47, 0x3F, 0x57), f"{label}: {i.mnemonic} {i.op_str}")

        def test_every_exit_sets_rax(self):
            # every path into the exit site (the fall-through and each jump to it) sets rax = rsi (the result) just before
            fn, site = self.at("combat/CostReader"), self.at("combat/CostResult")
            body = self.insns(fn, site + 0x60)
            jumps = [i for i in body if i.mnemonic == "jmp" and i.op_str == hex(site)]
            self.assertGreaterEqual(len(jumps), 2)
            by_addr = {i.address: k for k, i in enumerate(body)}
            for j in jumps + [body[by_addr[site]]]:
                k = by_addr[j.address]
                prev = body[k - 1]
                if j.address == site:
                    self.assertEqual((prev.mnemonic, prev.op_str), ("mov", "rax, rsi"))
                else:
                    seen = [body[x] for x in range(max(0, k - 4), k)]
                    self.assertIn(("mov", "rax, rsi"), [(i.mnemonic, i.op_str) for i in seen], f"{label}: jump at {j.address:#x}")

        def test_payer_keeps_context(self):
            # combat/CostPay: r12 = rcx (the cost item copy) at entry, and neither rdi nor r12 written until the last read
            fn, last = self.at("combat/CostPay"), self.at("combat/CostPayLast")
            body = self.insns(fn, last)
            r12 = [i for i in body if "r12" in [i.reg_name(r) for r in i.regs_access()[1]] and i.mnemonic != "push"]
            self.assertEqual([(i.mnemonic, i.op_str) for i in r12], [("mov", "r12, rcx")], f"{label}: r12 writes {r12}")
            rdi = [i for i in body if any(i.reg_name(r) in ("rdi", "edi", "di", "dil") for r in i.regs_access()[1])]
            self.assertEqual(rdi, [], f"{label}: rdi written in the payer before its reads")
            reads = [i for i in body if i.mnemonic == "call" and int(i.op_str, 16) == self.at("combat/CostReader")]
            self.assertEqual(len(reads), 5)
            self.assertEqual(reads[0].address + 5, self.at("combat/CostPayFirst"))
            self.assertEqual(reads[-1].address + 5, last)

        def test_payer_caller_context(self):
            # the payer's one caller (actor_pay_usage_cost) holds its program context in rdi: mov rdi, rcx at its start
            pay = self.at("combat/CostPay")
            text_va, text_size = self.image.sections[".text"]
            img = self.image.img
            sites = []
            i = img.find(b"\xe8", text_va, text_va + text_size)
            while i != -1:
                if i + 5 + int.from_bytes(img[i + 1:i + 5], "little", signed=True) == pay:
                    sites.append(i)
                i = img.find(b"\xe8", i + 1, text_va + text_size)
            self.assertEqual(len(sites), 1, f"{label}: payer callers {sites}")
            head = self.insns(sites[0] - 0x110, sites[0] + 5)
            body = head[next(k for k, x in enumerate(head) if (x.mnemonic, x.op_str) == ("mov", "rdi, rcx")):]
            self.assertEqual([(x.mnemonic, x.op_str) for x in body if any(x.reg_name(r) in ("rdi", "edi") for r in x.regs_access()[1])],
                             [("mov", "rdi, rcx")])

        def test_regen_site(self):
            # at the site xmm2 is the rate per second, multiplied by xmm1 (the step's seconds) and added to [r15+8]
            site = self.at("combat/RegenRate")
            seq = [(i.mnemonic, i.op_str) for i in self.insns(site, site + 16)]
            self.assertEqual(seq[:3], [("mulss", "xmm2, xmm1"), ("addss", "xmm2, dword ptr [r15 + 8]"),
                                       ("movss", "dword ptr [r15 + 8], xmm2")])
            fn = self.at("combat/RegenRamp")
            pushes = [i.op_str for i in self.insns(fn, fn + 0x20) if i.mnemonic == "push"]
            self.assertEqual(pushes, ["rsi", "rdi", "r14"])
            # each pool's call: the return address is right after a call into the ramp, inside its program
            for pool in ("Health", "Stamina", "Mana", "BodyHeat"):
                ret = self.at(f"combat/RegenRet{pool}")
                call = self.insns(ret - 5, ret)[0]
                self.assertEqual((call.mnemonic, int(call.op_str, 16)), ("call", fn), pool)

        def test_no_branch_into_patches(self):
            # the hooks backend may need an absolute 14-byte jump: no branch of the function may land inside it
            for fn_name, site_name in (("combat/CostReader", "combat/CostResult"), ("combat/RegenRamp", "combat/RegenRate")):
                fn, site = self.at(fn_name), self.at(site_name)
                n = 0
                for i in self.insns(site, site + 32):
                    n += i.size
                    if n >= 14:
                        break
                for i in self.insns(fn, site + 0x100):
                    if (i.mnemonic.startswith("j") or i.mnemonic == "call") and i.op_str.startswith("0x"):
                        t = int(i.op_str, 16)
                        self.assertFalse(site < t < site + n, f"{label} {site_name}: branch at {i.address:#x} to {t:#x} inside +{n}")

        def off_after(self, at, old, new, feature, other):
            _, _, features = Resolver(changed(self.image, at, old, new), self.doc).run()
            self.assertFalse(features.get(feature), f"{label}: {feature} still on after {old.hex()} -> {new.hex()} at {at:#x}")
            self.assertTrue(features.get(other), f"{label}: {other} went off too")

        def test_reader_push_order_changed(self):
            # push rdi; push r12 -> push rsi; push r12: the saved-rdi slot would hold another register
            fn = self.at("combat/CostReader")
            at = self.image.img.find(bytes.fromhex("55574154"), fn, fn + 0x20)
            self.assertGreater(at, 0)
            self.off_after(at, bytes.fromhex("5557"), bytes.fromhex("5556"), "combat.cost", "combat.regen_rate")

        def test_payer_saves_other_register(self):
            # mov [rsp+...], rdi -> rsi before the first read: the payer's context would not be what it keeps
            at = self.at("combat/CostPayFirst") - 18
            self.off_after(at, bytes.fromhex("4889bc24"), bytes.fromhex("4889b424"), "combat.cost", "combat.regen_rate")

        def test_exit_result_register_changed(self):
            # mov rax, rsi -> mov rax, rdi before the exit: the result would not be in rax
            site = self.at("combat/CostResult")
            self.off_after(site - 3, bytes.fromhex("488bc6"), bytes.fromhex("488bc7"), "combat.cost", "combat.regen_rate")

        def test_rate_register_changed(self):
            # mulss xmm2, xmm1 -> mulss xmm2, xmm0: the seconds would not be xmm1
            site = self.at("combat/RegenRate")
            self.off_after(site, bytes.fromhex("f30f59d1"), bytes.fromhex("f30f59d0"), "combat.regen_rate", "combat.cost")

        def test_file_declares_its_names(self):
            own = json.loads(FILE.read_text())
            for name in NAMES:
                if name != "combat/RegenProgram":
                    self.assertIn(name, own["symbols"])
            self.assertEqual(set(own["features"]), {"combat.cost", "combat.regen_rate"})

    CostRegenSigdbTest.__name__ = CostRegenSigdbTest.__qualname__ = "CostRegenSigdb_" + label.replace(" ", "_")
    return CostRegenSigdbTest


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", action="append", default=[], type=Path, help="a pinned server or client exe (read only)")
    args, rest = ap.parse_known_args()
    exes = list(args.exe)
    if not exes:
        exes = [Path(os.environ[k]) for k in ("KILN_SERVER_EXE", "KILN_CLIENT_EXE") if os.environ.get(k)]
    if not exes:
        print("costregen_sigdb_test: no --exe and no KILN_SERVER_EXE / KILN_CLIENT_EXE: skipped")
        return 0
    suite = unittest.TestSuite()
    for path in exes:
        with path.open("rb") as stream:
            sha = hashlib.file_digest(stream, "sha256").hexdigest()
        if sha not in PINNED:
            ap.error(f"{path}: not a pinned build (sha256 {sha})")
        side, label, want = PINNED[sha]
        suite.addTests(unittest.defaultTestLoader.loadTestsFromTestCase(cases(path, side, label, want)))
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())

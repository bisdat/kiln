#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Statically qualify kiln.special_ability (sigdb feature abilities.special_full) on read-only PE copies.

    python3 -I native/services/players/tests/special_full_sigdb_test.py [--client <exe>]... [--server <exe>]...

Per exe: the feature resolves; the site is exactly `mov eax, [rsp + max]; cmp [rsp + previous], eax; jge skip;
cmp edi, eax; jl skip` with no branch into its first 8 bytes; edi is dead after the test on both outcomes (the send
path and the skip target write rdi/edi before reading it), so raising it changes nothing but the outcome; the send path
creates the NotifyEvent (type hash and size in the pattern); r12 holds the ProgramContext at the site (the update
writes r12 only from rcx at entry, from its home slot, or with the loop's 32-bit entity compare, which is reloaded
from the home slot on every path to the test).
"""
import argparse
from pathlib import Path
import re
import sys
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))

from capstone import CS_ARCH_X86, CS_MODE_64, CS_GRP_JUMP, Cs  # noqa: E402
from capstone.x86 import X86_OP_IMM  # noqa: E402
from defs import Tree  # noqa: E402
from peimg import Image  # noqa: E402
from sigdb_check import Resolver  # noqa: E402

FEATURE = "abilities.special_full"
EXES = []  # (side, path)


def md():
    m = Cs(CS_ARCH_X86, CS_MODE_64)
    m.detail = True
    return m


class Definitions(unittest.TestCase):
    def test_shared_file(self):
        for side in ("client", "server"):
            feat = Tree(ROOT / "sigdb" / "symbols" / f"{side}.json").doc["features"][FEATURE]
            self.assertIn("abilities/SpecialAbilityChargeCheck", feat["symbols"])
            self.assertIn("storage.kind", feat["constants"])

    def test_no_hardcoded_offsets(self):
        for rel in ("native/services/players/special_full.cpp", "native/services/players/special_full_logic.h"):
            text = (ROOT / rel).read_text(encoding="utf-8")
            code = "\n".join(l.split("//")[0] for l in text.splitlines())
            hits = [h for h in re.findall(r"\b0x[0-9a-fA-F]{2,}\b", code) if h.lower() != "0x7fffffffull"]
            self.assertEqual(hits, [], rel)


def exe_case(side, path):
    class Exe(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.img = Image(str(path))
            cls.syms, cls.consts, cls.feats = Resolver(cls.img, Tree(ROOT / "sigdb" / "symbols" / f"{side}.json").doc).run()

        def test_site(self):
            self.assertTrue(self.feats.get(FEATURE), f"{path}: {FEATURE} off")
            fn = self.syms["abilities/SpecialAbilityUpdate"]["rva"]
            site = self.syms["abilities/SpecialAbilityChargeCheck"]["rva"]
            mx, old = self.consts["abilities/sa.max_slot"]["value"], self.consts["abilities/sa.old_slot"]["value"]
            code = list(md().disasm(self.img.img[fn:fn + 1536], fn))
            at = {i.address: n for n, i in enumerate(code)}
            self.assertIn(site, at, "the site is an instruction boundary")
            k = at[site]
            text = [f"{i.mnemonic} {i.op_str}" for i in code[k:k + 5]]
            self.assertEqual(text[0], f"mov eax, dword ptr [rsp + {hex(mx)}]")
            self.assertEqual(text[1], f"cmp dword ptr [rsp + {hex(old)}], eax")
            self.assertTrue(text[2].startswith("jge ") and text[3] == "cmp edi, eax" and text[4].startswith("jl "))
            self.assertEqual(code[k].size + code[k + 1].size, 8)
            targets = {i.operands[0].imm for i in code if i.group(CS_GRP_JUMP) and i.operands and
                       i.operands[0].type == X86_OP_IMM}
            self.assertEqual(targets & set(range(site + 1, site + 8)), set(), "no branch into the hooked bytes")

            # edi is dead after the test: the send path loads rdi before using it; the skip target writes edi first.
            self.assertTrue(f"{code[k + 5].mnemonic} {code[k + 5].op_str}".startswith("mov rdi, qword ptr [rbp"))
            skip = code[k + 4].operands[0].imm
            self.assertEqual(skip, code[k + 2].operands[0].imm, "both outcomes of the test meet at one skip target")
            for i in code[at[skip]:at[skip] + 12]:
                s = f"{i.mnemonic} {i.op_str}"
                if re.match(r"movzx edi, |mov edi, |mov rdi, ", s):
                    break
                self.assertNotRegex(i.op_str, r"\b(edi|rdi|di|dil)\b", f"edi read before written at the skip target: {s}")
            else:
                self.fail("the skip target does not write edi")

            # r12 = ProgramContext at the site.
            writes = [f"{i.mnemonic} {i.op_str}" for i in code[:k] if re.match(r"r12[d]?,", i.op_str) and
                      i.mnemonic in ("mov", "movzx", "lea", "xor", "add", "sub")]
            allowed = {"mov r12, rcx", "mov r12, qword ptr [rbp + 0x30]", "mov r12d, dword ptr [r15]"}
            self.assertLessEqual(set(writes), allowed, writes)
            self.assertGreaterEqual(writes.count("mov r12, qword ptr [rbp + 0x30]"), 2)

    Exe.__name__ = f"SpecialFull_{side}_{Path(path).parent.name}"
    return Exe


def load_tests(loader, tests, pattern):
    suite = unittest.TestSuite()
    suite.addTests(loader.loadTestsFromTestCase(Definitions))
    for side, p in EXES:
        suite.addTests(loader.loadTestsFromTestCase(exe_case(side, p)))
    return suite


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--client", action="append", default=[])
    ap.add_argument("--server", action="append", default=[])
    args, rest = ap.parse_known_args()
    EXES = [("client", c) for c in args.client] + [("server", s) for s in args.server]
    unittest.main(argv=[sys.argv[0]] + rest)

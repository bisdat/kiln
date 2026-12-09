#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Qualify spawn.owner sigdb entries on read-only Steam server and client binaries.

    python3 -I native/services/spawn/tests/spawn_owner_sigdb_test.py \
        --exe /path/to/enshrouded_server.exe --exe /path/to/enshrouded.exe
"""
import argparse
import copy
import hashlib
import os
from pathlib import Path
import re
import sys
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))

from defs import Tree  # noqa: E402
from peimg import Image  # noqa: E402
from sides import merged  # noqa: E402
from sigdb_check import Resolver, parse  # noqa: E402

FEATURE = "spawn.owner"
SITES = ("items/CommandCreateEntity", "spawn/ActorSpawnEntity", "abilities/SpawnFromImpact")

# sha256 -> (side, label, rvas of SITES)
PINNED = {
    "3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956":
        ("server", "server 27094742", (0x5FEF40, 0x431C0, 0x18FAA0)),
    "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33":
        ("client", "client 27093864", (0x966030, 0x227570, 0x3F0890)),
}


def mutated(image, rva, old_byte):
    raw = bytearray(image.img)
    assert raw[rva] == old_byte, f"expected 0x{old_byte:02x} at 0x{rva:x}, got 0x{raw[rva]:02x}"
    raw[rva] ^= 0xFF
    out = copy.copy(image)
    out.img = bytes(raw)
    va, vsz = out.sections[".text"]
    out.text = out.img[va:va + vsz]
    return out


def make_suite(path, side, label, want):
    class SpawnOwnerSigdbTest(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.image = Image(path)
            cls.tree = Tree(ROOT / "sigdb" / "symbols" / f"{side}.json")
            cls.doc = merged(ROOT / "sigdb" / "symbols" / f"{side}.json")
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()

        def test_tree_clean(self):
            self.assertFalse(self.tree.problems, self.tree.problems)

        def test_sites_resolve_and_feature_on(self):
            self.assertTrue(self.features.get(FEATURE), f"{label}: {FEATURE} off")
            for sym, rva in zip(SITES, want):
                with self.subTest(symbol=sym):
                    res = self.symbols.get(sym, {})
                    self.assertTrue(res.get("ok"), f"{label} {sym}: {res}")
                    self.assertEqual(res["rva"], rva, f"{label} {sym}")
            call_probe = self.symbols.get("@spawn/ActorSpawnCall", {})
            self.assertTrue(call_probe.get("ok"), f"{label} @spawn/ActorSpawnCall: {call_probe}")
            storage_next = self.constants.get("items/storage.next_id", {})
            self.assertTrue(storage_next.get("ok"), f"{label} items/storage.next_id: {storage_next}")
            # Verify SpawnFromImpact double-dereferences [ctx + ctx_iter_ctx] -> [rcx] before calling JobCmdBuf/CurrentEntityId.
            imp_rva = self.symbols["abilities/SpawnFromImpact"]["rva"]
            ctx_off = self.constants["abilities/impact_ctx.iter_ctx"]["value"]
            double_deref = bytes([0x49, 0x8B, 0x4F, ctx_off, 0x48, 0x8B, 0x09, 0xE8])
            self.assertIn(double_deref, self.image.img[imp_rva:imp_rva + 0x2000],
                          f"{label}: expected double-deref [[ctx+0x{ctx_off:x}]] in SpawnFromImpact")
            game_src = (ROOT / "native" / "services" / "spawn" / "game.cpp").read_text(encoding="utf-8")
            m = re.search(r"bool seh_impact_hint\([^\)]*\)\s*\{(.*?)\n\}", game_src, re.S)
            self.assertIsNotNone(m, "seh_impact_hint missing from game.cpp")
            body = m.group(1)
            self.assertNotIn("g_current_entity_id(iter_ctx", body,
                             "game.cpp passes EcsIterCtx* directly to g_current_entity_id without dereferencing *iter_ctx")
            self.assertRegex(body, r"\*reinterpret_cast<const uintptr_t\*>\(iter_ctx\)",
                             "game.cpp seh_impact_hint must dereference EcsIterCtx* -> EcsIter*")

        def test_mutation_disables_feature_only(self):
            # Each spawn.owner site turn-off disables spawn.owner; mutations to spawn.owner-only sites leave all
            # other enabled features intact (CommandCreateEntity is shared with player_storage).
            base_on = {k for k, v in self.features.items() if v and k != FEATURE}
            cmd_rva, actor_rva, impact_rva = want
            # Mutate each direct strategy / probe so spawn.owner must turn off:
            # 1) items/CommandCreateEntity prologue
            m_cmd = mutated(self.image, cmd_rva, self.image.img[cmd_rva])
            _, _, feats_cmd = Resolver(m_cmd, self.doc).run()
            self.assertFalse(feats_cmd.get(FEATURE), f"{label}: {FEATURE} stayed on after mutating items/CommandCreateEntity")

            # 2) abilities/SpawnFromImpact prologue
            m_imp = mutated(self.image, impact_rva, self.image.img[impact_rva])
            _, _, feats_imp = Resolver(m_imp, self.doc).run()
            self.assertFalse(feats_imp.get(FEATURE), f"{label}: {FEATURE} stayed on after mutating abilities/SpawnFromImpact")
            for k in base_on:
                self.assertTrue(feats_imp.get(k), f"{label}: unrelated feature {k} turned off after SpawnFromImpact mutation")

            # 3) spawn/ActorSpawnEntity rel32 target mismatch inside @spawn/ActorSpawnCall (find[0])
            scope_sym = self.doc["symbols"]["@spawn/ActorSpawnCall"]["find"][0]["scope"]["symbol"]
            scope_lo = self.symbols[scope_sym]["rva"]
            scope_hi = scope_lo + self.doc["symbols"]["@spawn/ActorSpawnCall"]["find"][0]["scope"]["size"]
            rx, holes, _ = parse(self.doc["symbols"]["@spawn/ActorSpawnCall"]["find"][0]["pattern"])
            call_match = rx.search(self.image.img, scope_lo, scope_hi)
            self.assertIsNotNone(call_match)
            rel32_rva = call_match.start() + holes[0][2]
            m_actor = mutated(mutated(self.image, actor_rva, self.image.img[actor_rva]), rel32_rva, self.image.img[rel32_rva])
            syms_actor, _, feats_actor = Resolver(m_actor, self.doc).run()
            self.assertFalse(syms_actor["spawn/ActorSpawnEntity"].get("ok"), f"{label}: spawn/ActorSpawnEntity stayed ok")
            self.assertFalse(feats_actor.get(FEATURE), f"{label}: {FEATURE} stayed on after mutating ActorSpawnEntity+call")
            for k in base_on:
                self.assertTrue(feats_actor.get(k), f"{label}: unrelated feature {k} turned off after ActorSpawnEntity mutation")

    SpawnOwnerSigdbTest.__name__ = f"SpawnOwnerSigdb_{label.replace(' ', '_')}"
    return SpawnOwnerSigdbTest


def _suite_from_paths(paths):
    suite = unittest.TestSuite()
    loader = unittest.TestLoader()
    for p in paths:
        sha = hashlib.sha256(Path(p).read_bytes()).hexdigest()
        if sha not in PINNED:
            raise SystemExit(f"unpinned executable {p}: sha256={sha}")
        side, label, want = PINNED[sha]
        suite.addTests(loader.loadTestsFromTestCase(make_suite(p, side, label, want)))
    return suite


def load_tests(loader, tests, pattern):
    paths = [p for p in (os.environ.get("KILN_SERVER_EXE"), os.environ.get("KILN_CLIENT_EXE")) if p and Path(p).is_file()]
    if not paths:
        class SpawnOwnerSigdbSkipped(unittest.TestCase):
            @unittest.skip("set KILN_SERVER_EXE and/or KILN_CLIENT_EXE to run spawn.owner sigdb qualification")
            def test_skipped(self):
                pass
        return unittest.TestSuite(loader.loadTestsFromTestCase(SpawnOwnerSigdbSkipped))
    return _suite_from_paths(paths)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", action="append", required=True)
    args = ap.parse_args()
    res = unittest.TextTestRunner(verbosity=2).run(_suite_from_paths(args.exe))
    return 0 if res.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())

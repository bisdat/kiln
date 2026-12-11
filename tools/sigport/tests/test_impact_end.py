# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for the game's end path of an impact instance (sigdb feature impact.end, kiln#116;
sigdb/symbols/server.d/impact-pool.json; docs/re/impact.md section 10 "How an instance ends"). These tests never
execute a game binary.

What they pin, on client 26430625 and server 26430253 (and again on client 27234833 and server 27235125):
- impact/ScheduleEnd(ImpactSystem*, impact id): the only function that puts an instance on the ImpactSystem's pending
  list (+0xE8 data, +0xF0 count) and sets ShutdownScheduled (0x80 at instance +0x1F2). Its one direct caller is
  impact/ImpactDestroyed, keen::ecs::Impact's destroy callback, which passes the component's impactId (+0x14); world
  setup registers that callback for the Impact component's hash.
- impact/DrainEnds: called once, at the start of impact_simulation's update, with that update's iterator.
- createImpactInstance's one direct caller is impact_initialize's update, which stores the new id at Impact +0x14.

On the two new builds only (kiln#116 re-measure; no old-build exe copies were at hand to check these on 264306xx):
- ScheduleEnd rejects id 0, an id whose block or slot is out of range and an id whose generation is not the slot's
  (the slot's free bit is stripped before the compare; a freed slot holds an even generation, a live one an odd one).
  It returns when ShutdownScheduled is already set, sets the flag *before* the push, and on a failed push logs
  "Could not defer Shutdown of impact. Trigger Overflow" and sets ImpactSystem +0x1D0, which makes DrainEnds rescan
  every live slot for flagged instances. Nothing else references ScheduleEnd (no lea, no pointer in the image).
- ImpactDestroyed checks Initialized (0x01) through the instance lookup before it calls ScheduleEnd.
- DrainEnds calls EndInstance for every listed id whose slot still matches, then empties the list. EndInstance runs
  codeShutdown only when Initialized and not CleanupDone and the program exists, and always ends in FreeInstance,
  whose last call frees the slot (generation + 1, bit 31, block and pool live counts - 1).
- The only other setter of ShutdownScheduled is impact_cleanup's worker (DSELF instances).
- impact_simulation runs an instance only when the lookup of Impact.impactId finds it Initialized (a stale id is
  skipped); its own detach path ends the instance at once and writes 0 to Impact.impactId. impact_initialize creates
  an instance only when the lookup does not find a live Initialized one.
- spawn/DestroyEntity's component-callback core skips the callbacks in mode 4; one function calls the core in mode 4,
  reached from one caller that walks the 32 x 0xB8 snapshot ring. No DestroyEntity caller passes mode 4.

    KILN_IMPACT_CLIENT_EXE=<read-only copy of enshrouded.exe 26430625> \\
    KILN_IMPACT_SERVER_EXE=<read-only copy of enshrouded_server.exe 26430253> \\
    KILN_IMPACT_CLIENT_NEW_EXE=<read-only copy of enshrouded.exe 27234833> \\
    KILN_IMPACT_SERVER_NEW_EXE=<read-only copy of enshrouded_server.exe 27235125> \\
        python3 -I -m unittest tools/sigport/tests/test_impact_end.py
"""
import bisect
from collections import defaultdict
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
from sigdb_check import Resolver

ROOT = Path(__file__).resolve().parents[3]
FRAGMENT = ROOT / "sigdb/symbols/server.d/impact-pool.json"
# build key -> (side, env var, sha256)
BUILDS = {
    "client": ("client", "KILN_IMPACT_CLIENT_EXE",
               "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77"),        # client 26430625
    "server": ("server", "KILN_IMPACT_SERVER_EXE",
               "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2"),        # server 26430253
    "client_new": ("client", "KILN_IMPACT_CLIENT_NEW_EXE",
                   "598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6"),    # client 27234833
    "server_new": ("server", "KILN_IMPACT_SERVER_NEW_EXE",
                   "41bef0566eefafc2c40e44d40d3c95249c718958f11a4677980a063e9fa35ea3"),    # server 27235125
}
# sigdb symbol -> rva per build, from the static readings in docs/re/impact.md section 10
SITES = {
    "impact/ScheduleEnd": {"client": 0x1237F40, "server": 0x98EE20, "client_new": 0x1267430, "server_new": 0x9A09D0},
    "impact/ImpactDestroyed": {"client": 0x287E70, "server": 0x985C0, "client_new": 0x28A560, "server_new": 0x99650},
    "impact/DrainEnds": {"client": 0x12398F0, "server": 0x9907D0, "client_new": 0x1268E20, "server_new": 0x9A23C0},
}
# the end path's unnamed functions on the new builds (not sigdb symbols; derived from code by the tests below)
END_PATH_NEW = {
    "EndInstance": {"client_new": 0x1271590, "server_new": 0x9AAD40},
    "FreeInstance": {"client_new": 0x1268170, "server_new": 0x9A1710},
    "SlotFree": {"client_new": 0x1267720, "server_new": 0x9A0CC0},
    "IsInitialized": {"client_new": 0x126D3B0, "server_new": 0x9A6950},
    "HasFlag": {"client_new": 0x126D360, "server_new": 0x9A6900},
    "EndById": {"client_new": 0x1271560, "server_new": 0x9AAD10},
    "PendingPush": {"client_new": 0x1273F50, "server_new": 0x9AD7E0},
    "CleanupWorker": {"client_new": 0x1265A00, "server_new": 0x99EFA0},
    "DestroyCore": {"client_new": 0x9C1F50, "server_new": 0x65ADC0},
    "Mode4Destroy": {"client_new": 0x97EA00, "server_new": 0x617870},
    "InstanceLookup": {"client_new": 0x126BAC0, "server_new": 0x9A5060},
}
CONSTANTS = {"impact/sys.pending": 0xE8, "impact/sys.pending_count": 0xF0, "impact/comp.instance": 0x14}
IMPACT_HASH = 0xD6086B0D  # FNV-1a-32("keen::ecs::Impact")
IMPACT_INITIALIZED_HASH = 0xADF19F25  # FNV-1a-32("keen::ecs::ImpactInitialized")
OVERFLOW_LOG = b"[impact] Could not defer Shutdown of impact. Trigger Overflow\0"


def fnv(s):
    h = 0x811C9DC5
    for b in s.encode():
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


class EndDefinitions(unittest.TestCase):
    """What needs no exe: the fragment's shape."""

    def test_the_feature_names_the_end_path(self):
        doc = json.loads(FRAGMENT.read_text())
        f = doc["features"]["impact.end"]
        self.assertEqual(sorted(SITES), sorted(f["symbols"]))
        self.assertEqual(sorted(CONSTANTS), sorted(f["constants"]))
        for name in SITES:
            self.assertIn(name, doc["symbols"])
        self.assertEqual(IMPACT_HASH, fnv("keen::ecs::Impact"))
        self.assertEqual(IMPACT_INITIALIZED_HASH, fnv("keen::ecs::ImpactInitialized"))

    def test_the_client_composition_carries_it(self):
        self.assertIn("impact.end", merged(ROOT / "sigdb/symbols/client.json")["features"])
        self.assertIn("impact.end", merged(ROOT / "sigdb/symbols/server.json")["features"])

    def test_the_new_build_records_agree(self):
        for build in ("client_new", "server_new"):
            side, _, sha = BUILDS[build]
            rec = ROOT / f"sigdb/builds/{side}/{sha}.json"
            if not rec.exists():
                self.skipTest(f"no build record {rec.name}")
            syms = json.loads(rec.read_text())["symbols"]
            for name, rvas in SITES.items():
                self.assertEqual(rvas[build], int(syms[name], 16), name)  # records store "0x..." strings


class _Side(unittest.TestCase):
    build = None

    @classmethod
    def setUpClass(cls):
        if cls.build is None:
            raise unittest.SkipTest("base class")
        cls.side, env, cls.sha = BUILDS[cls.build]
        exe = os.environ.get(env)
        if not exe:
            raise unittest.SkipTest(f"set {env} to a read-only copy of the {cls.build} exe")
        cls.exe = Path(exe)
        cls.image = Image(cls.exe)
        cls.resolver = Resolver(cls.image, merged(ROOT / f"sigdb/symbols/{cls.side}.json"))
        cls.syms, cls.consts, cls.features = cls.resolver.run()
        raw = cls.exe.read_bytes()
        pe = struct.unpack_from("<I", raw, 0x3C)[0]
        va, size = struct.unpack_from("<II", raw, pe + 24 + 112 + 3 * 8)  # PE32+ data directory 3: exceptions
        img = cls.image.img
        cls.rows = sorted(struct.unpack_from("<III", img, va + i) for i in range(0, size - 11, 12))
        cls.starts = [r[0] for r in cls.rows]
        lo, hi = cls.resolver.text_lo, cls.resolver.text_hi
        text = bytes(img[lo:hi])
        cls.text_lo, cls.text = lo, text
        # every E8/E9 rel32 in .text that lands inside .text, by target (some are bytes inside other instructions;
        # the tests only ever ask about known function starts)
        cls.calls = defaultdict(list)
        for m in re.finditer(rb"[\xe8\xe9]", text):
            s = m.start()
            if s + 5 <= len(text):
                t = lo + s + 5 + struct.unpack_from("<i", text, s + 1)[0]
                if lo <= t < hi:
                    cls.calls[t].append((lo + s, text[s]))

    @classmethod
    def at(cls, name):
        return SITES[name][cls.build]

    @classmethod
    def row_at(cls, rva):
        i = bisect.bisect_right(cls.starts, rva) - 1
        return cls.rows[i] if i >= 0 and cls.rows[i][0] <= rva < cls.rows[i][1] else None

    @classmethod
    def function_of(cls, rva):
        img = cls.image.img
        chunk = cls.row_at(rva)
        if chunk is None:
            return None
        for _ in range(8):  # UNW_FLAG_CHAININFO: the parent RUNTIME_FUNCTION follows the unwind codes
            info = chunk[2]
            if not (img[info] >> 3) & 4:
                return chunk[0]
            n = img[info + 2]
            parent = struct.unpack_from("<I", img, info + 4 + ((n + 1) & ~1) * 2)[0]
            chunk = cls.row_at(parent)
        return None

    def program_update(self, name):
        img = bytes(self.image.img)
        text = img.find(b"\0" + name.encode() + b"\0") + 1
        self.assertGreater(text, 0, name)
        ref = img.find(struct.pack("<QQ", self.image.base + text, len(name)))
        self.assertGreater(ref, 0, name)
        upd = struct.unpack_from("<Q", img, ref + 16)[0]
        return upd - self.image.base if upd else None

    def lea_refs(self, target):
        """RIP-relative lea r64, [rip+d] (48/4C 8D modrm 05..3D) whose target is `target`."""
        out = []
        t = self.text
        for m in re.finditer(rb"[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]", t):
            s = m.start()
            if s + 7 <= len(t) and self.text_lo + s + 7 + struct.unpack_from("<i", t, s + 3)[0] == target:
                out.append(self.text_lo + s)
        return out

    def test_exact_build(self):
        self.assertEqual(self.sha, hashlib.sha256(self.exe.read_bytes()).hexdigest())

    def test_the_feature_resolves_at_the_reviewed_places(self):
        self.assertTrue(self.features.get("impact.end"))
        self.assertTrue(self.features.get("impact.pool"))
        for name in SITES:
            self.assertEqual(self.at(name), self.syms[name]["rva"], name)
        for name, value in CONSTANTS.items():
            self.assertTrue(self.consts[name]["ok"], name)
            self.assertEqual(value, self.consts[name]["value"], name)

    def test_schedule_end_has_one_caller_the_impact_components_destroy_callback(self):
        calls = self.calls[self.at("impact/ScheduleEnd")]
        self.assertEqual(1, len(calls), calls)
        site, op = calls[0]
        self.assertEqual(0xE8, op)
        self.assertEqual(self.at("impact/ImpactDestroyed"), self.function_of(site))
        # the callback is no one's direct callee: world setup registers it for the Impact component
        self.assertEqual([], self.calls[self.at("impact/ImpactDestroyed")])
        refs = self.lea_refs(self.at("impact/ImpactDestroyed"))
        self.assertEqual(1, len(refs), refs)
        img = self.image.img
        # the registration loads the component hash with `mov edx, [rip+d]` just before the lea of the callback
        lea = refs[0]
        mov = lea - 6
        self.assertEqual(b"\x8b\x15", bytes(img[mov:mov + 2]))
        slot = mov + 6 + struct.unpack_from("<i", img, mov + 2)[0]
        self.assertEqual(IMPACT_HASH, struct.unpack_from("<I", img, slot)[0])

    def test_drain_runs_at_the_start_of_impact_simulation(self):
        calls = self.calls[self.at("impact/DrainEnds")]
        self.assertEqual(1, len(calls), calls)
        self.assertEqual(self.program_update("impact_simulation"), self.function_of(calls[0][0]))

    def test_create_instance_is_impact_initializes_alone(self):
        calls = self.calls[self.syms["abilities/CreateInstance"]["rva"]]
        self.assertEqual(1, len(calls), calls)
        site = calls[0][0]
        self.assertEqual(self.program_update("impact_initialize"), self.function_of(site))
        # the id goes to Impact +0x14 right after (mov ebx, eax ... mov [rax+0x14], ebx)
        window = bytes(self.image.img[site:site + 0x40])
        self.assertIn(b"\x89\x58\x14", window)


class _NewSide(_Side):
    """The kiln#116 re-measure (server 27235125 / client 27234833): what a mod-driven release relies on."""

    def code(self, rva, size):
        return bytes(self.image.img[rva:rva + size])

    def rel32(self, site):
        """Target of the E8/E9 at `site`."""
        img = self.image.img
        self.assertIn(img[site], (0xE8, 0xE9), hex(site))
        return site + 5 + struct.unpack_from("<i", img, site + 1)[0]

    def find_in(self, rva, size, pattern, count=1):
        """Offsets (rva) of `pattern` (bytes regex) inside [rva, rva+size); asserts how many."""
        hits = [rva + m.start() for m in re.finditer(pattern, self.code(rva, size), re.S)]
        self.assertEqual(count, len(hits), (hex(rva), pattern, [hex(h) for h in hits]))
        return hits

    def short_target(self, site):
        """Target of the short jcc/jmp at `site` (opcode 70..7F / EB)."""
        img = self.image.img
        return site + 2 + struct.unpack_from("<b", img, site + 1)[0]

    def end(self, name):
        return END_PATH_NEW[name][self.build]

    def callers(self, target):
        return sorted({self.function_of(site) for site, _ in self.calls[target]})

    def test_schedule_end_checks_the_slot_and_the_flag_before_it_touches_anything(self):
        se = self.at("impact/ScheduleEnd")
        size = self.row_at(se)[1] - se
        body = self.code(se, size)
        self.assertTrue(body.startswith(b"\x85\xd2\x0f\x84"))  # id 0: return
        # block index < ImpactSystem+0x90 (block count), slot index < block+0x10 (capacity): else return
        self.find_in(se, size, rb"\x4c\x3b\x83\x90\x00\x00\x00\x0f\x83")
        self.find_in(se, size, rb"\x49\x3b\x4c\x00\x10\x0f\x83")
        # generation: shr edx, 24; mov eax, [slot]; btr eax, 31 (the free bit); cmp eax, edx; jne return
        gen, = self.find_in(se, size, rb"\xc1\xea\x18\x41\x8b\x00\x0f\xba\xf0\x1f\x3b\xc2\x75")
        # already ShutdownScheduled (0x80): movzx eax, byte [inst+0x1f2]; test al, al; js return
        sched, = self.find_in(se, size, rb"\x0f\xb6\x81\xf2\x01\x00\x00\x84\xc0\x78")
        # the first write: or al, 0x80; ...; mov [inst+0x1f2], al -- then the push (lea rcx, [sys+0xe8]; call)
        flag, = self.find_in(se, size, rb"\x0c\x80\x48\x8d\x54\x24\x58\x88\x81\xf2\x01\x00\x00")
        push, = self.find_in(se, size, rb"\x48\x8d\x8b\xe8\x00\x00\x00\xe8")
        self.assertLess(gen, sched)
        self.assertLess(sched, flag)
        self.assertLess(flag, push)  # the flag is set before the push
        self.assertEqual(1, body.count(b"\xf2\x01\x00\x00\x80") + body.count(b"\x88\x81\xf2\x01\x00\x00"))
        # every early-out lands on the same epilogue (add rsp, 0x40; pop rbx; ret)
        epilogue, = self.find_in(se, size, rb"\x48\x83\xc4\x40\x5b\xc3")
        self.assertEqual(epilogue, self.short_target(gen + 12))
        self.assertEqual(epilogue, self.short_target(sched + 9))
        push_fn = self.rel32(push + 7)
        self.assertEqual(self.end("PendingPush"), push_fn)
        self.assertEqual([se], self.callers(push_fn))
        # a failed push (rax 0): log the overflow and set ImpactSystem+0x1d0 (DrainEnds then rescans the slots)
        fail, = self.find_in(se, size, rb"\x48\x85\xc0\x75.{4,40}?\x48\x8d\x15(.{4}).{0,40}?\xc6\x83\xd0\x01\x00\x00\x01")
        m = re.search(rb"\x48\x8d\x15", self.code(fail, 0x40))
        lea = fail + m.start()
        s = lea + 7 + struct.unpack_from("<i", self.image.img, lea + 3)[0]
        self.assertEqual(OVERFLOW_LOG, bytes(self.image.img[s:s + len(OVERFLOW_LOG)]))

    def test_nothing_else_references_schedule_end(self):
        se = self.at("impact/ScheduleEnd")
        self.assertEqual([], self.lea_refs(se))
        self.assertEqual(-1, bytes(self.image.img).find(struct.pack("<Q", self.image.base + se)))
        self.assertEqual([0xE8], [op for _, op in self.calls[se]])

    def test_the_destroy_callback_checks_initialized_first(self):
        cb = self.at("impact/ImpactDestroyed")
        # mov rdi, [arg+0x18] (the component); mov edx, [rdi+0x14] (impactId); call IsInitialized; test al, al; je
        site, = self.find_in(cb, 0x40, rb"\x48\x8b\x79\x18\x48\x8b\xcb\x8b\x57\x14\xe8")
        isinit = self.rel32(site + 10)
        self.assertEqual(self.end("IsInitialized"), isinit)
        self.assertEqual(b"\x84\xc0\x74", self.code(site + 15, 3))
        lookup = self.rel32(isinit + 4)
        self.assertEqual(self.end("InstanceLookup"), lookup)
        if "abilities/InstanceLookup" in self.syms:
            self.assertEqual(self.syms["abilities/InstanceLookup"]["rva"], lookup)
        # a failed lookup returns 0; else (flags & Initialized)
        self.assertEqual(b"\x48\x85\xc0\x75\x05\x48\x83\xc4\x28\xc3\x0f\xb6\x80\xf2\x01\x00\x00\x24\x01",
                         self.code(isinit + 9, 19))
        # the lookup itself checks the generation (free bit stripped) and returns 0 on a mismatch
        self.find_in(lookup, 0x80, rb"\xc1\xea\x18\x41\x8b\x08\x0f\xba\xf1\x1f\x3b\xca\x4c\x0f\x45\xc0")

    def test_drain_ends_every_listed_instance_and_frees_its_slot(self):
        dr = self.at("impact/DrainEnds")
        size = self.row_at(dr)[1] - dr
        # +0x1d0 set (a push failed): walk every live slot and push each ShutdownScheduled instance, then clear it
        self.find_in(dr, 0x40, rb"\x44\x38\xa5\xd0\x01\x00\x00\x0f\x84")
        self.find_in(dr, size, rb"\x41\xf6\x86\xf2\x01\x00\x00\x80")
        self.find_in(dr, size, rb"\x44\x88\xa5\xd0\x01\x00\x00")
        # the walk: same generation check as ScheduleEnd, then EndInstance(instance, iterator); the list is emptied
        self.find_in(dr, size, rb"\x41\xc1\xe8\x18\x8b\x02\x0f\xba\xf0\x1f\x41\x3b\xc0\x75")
        site, = self.find_in(dr, size, rb"\x49\x8b\xd7\xe8")
        end_instance = self.rel32(site + 3)
        self.assertEqual(self.end("EndInstance"), end_instance)
        self.find_in(dr, size, rb"\x4c\x89\xa5\xf0\x00\x00\x00")  # count = 0 after the walk
        self.assertEqual(sorted([dr, self.end("EndById")]), self.callers(end_instance))
        # EndInstance: shutdown code only when Initialized, not CleanupDone and the program exists; all three
        # early-outs and the run fall through to one epilogue that tail-jumps to FreeInstance
        ei = end_instance
        init, = self.find_in(ei, 0xB5, rb"\xf6\xc3\x01\x74")
        done, = self.find_in(ei, 0xB5, rb"\xf6\xc3\x04\x75")
        prog, = self.find_in(ei, 0xB5, rb"\xe8.{4}\x4c\x8b\xc0\x48\x85\xc0\x74")
        self.assertEqual(self.syms["abilities/GetProgram"]["rva"], self.rel32(prog))
        epilogue, = self.find_in(ei, 0xB5, rb"\x4c\x8b\x06\x48\x8b\xd5\x48\x8b\xcf")
        for jcc in (init + 3, done + 3, prog + 11):
            self.assertEqual(epilogue, self.short_target(jcc))
        tail, = self.find_in(ei, 0xB5, rb"\x48\x83\xc4\x30\x5f\xe9")
        self.assertLess(epilogue, tail)
        self.assertNotIn(b"\x5f\xc3", self.code(ei, tail + 5 - ei))  # no pop rdi; ret before the tail jump
        free = self.rel32(tail + 5)
        self.assertEqual(self.end("FreeInstance"), free)
        self.assertEqual([ei], self.callers(free))
        # FreeInstance: flags = 0, then SlotFree(&ImpactSystem.pool, instance.id)
        self.find_in(free, 0x11B, rb"\x88\x9e\xf2\x01\x00\x00")
        site, = self.find_in(free, 0x11B, rb"\x8b\x16\x49\x8d\x4d\x78\xe8")
        slot_free = self.rel32(site + 6)
        self.assertEqual(self.end("SlotFree"), slot_free)
        # SlotFree: generation check, then generation + 1 and bit 31; block live - 1, pool live - 1
        self.find_in(slot_free, 0xD0, rb"\x41\x8b\x06\x0f\xba\xf0\x1f\x3b\xc2\x75")
        self.find_in(slot_free, 0xD0, rb"\x41\x8b\x06.{5}\xff\xc0\x0f\xba\xe8\x1f\x41\x89\x06")
        self.find_in(slot_free, 0xD0, rb"\x48\xff\x4e\x18\x48\xff\x4f\x58")
        # PoolAlloc gives every live slot an odd generation ((g & 0xfe) | 1), so a freed slot's even one never matches
        pa = self.syms["impact/PoolAlloc"]["rva"]
        self.find_in(pa, 0x100, rb"\x81\xe2\xfe\x00\x00\x00.{0,8}\x83\xca\x01")

    def test_impact_cleanup_is_the_only_other_shutdown_scheduler(self):
        hits = [self.text_lo + m.start() for m in re.finditer(rb"\x41?\x80[\x88-\x8f]\xfa\x01\x00\x00\x80", self.text)]
        # `or byte [slot+0x1fa], 0x80` (slot+8+0x1f2): the DSELF path of impact_cleanup's worker
        self.assertEqual(1, len(hits), [hex(h) for h in hits])
        worker = self.function_of(hits[0])
        self.assertEqual(self.end("CleanupWorker"), worker)
        self.assertEqual([self.program_update("impact_cleanup")], self.callers(worker))
        # it queues the entity's destroy (items/CmdDestroyEntity) before it pushes the id
        cmd = self.syms.get("items/CmdDestroyEntity", {}).get("rva")
        if cmd:
            self.assertIn(worker, self.callers(cmd))

    def test_the_run_path_skips_a_stale_id(self):
        sim = self.program_update("impact_simulation")
        run = self.syms["abilities/RunImpact"]["rva"]
        calls = self.calls[run]
        self.assertEqual(1, len(calls), calls)
        site = calls[0][0]
        self.assertEqual(sim, self.function_of(site))
        # Initialized comes from HasFlag(sys, Impact.impactId, 0); a failed lookup returns 0 -> no run
        before = self.code(site - 0x48, 0x48)
        self.assertIn(b"\x84\xc0\x74", before)
        has_flag = self.end("HasFlag")
        self.assertEqual(self.end("InstanceLookup"), self.rel32(has_flag + 8))
        self.assertEqual(b"\x4c\x8b\xd0\x48\x85\xc0\x75\x05\x48\x83\xc4\x28\xc3", self.code(has_flag + 13, 13))
        self.assertIn(sim, self.callers(has_flag))
        # the game's own detach (impact_simulation): EndById(iterator, id) at once, then Impact.impactId = 0
        by_id = self.end("EndById")
        calls = self.calls[by_id]
        self.assertEqual(1, len(calls), calls)
        self.assertEqual(sim, self.function_of(calls[0][0]))
        self.assertIn(b"\x89\x70\x14", self.code(calls[0][0], 0x40))
        self.assertEqual(self.end("EndInstance"), self.rel32(by_id + 0x1D))
        # ... and removes ImpactInitialized (command op 4 with the component hash)
        self.assertIn(b"\xc7\x40\x0c" + struct.pack("<I", IMPACT_INITIALIZED_HASH), self.code(calls[0][0] - 0x90, 0x90))

    def test_impact_initialize_creates_only_without_a_live_initialized_instance(self):
        create = self.syms["abilities/CreateInstance"]["rva"]
        site = self.calls[create][0][0]
        # test al, al (HasFlag Initialized); jne -> only queue ImpactInitialized again
        m = list(re.finditer(rb"\x84\xc0\x0f\x85", self.code(site - 0x60, 0x60)))
        self.assertEqual(1, len(m))
        jne = site - 0x60 + m[0].start() + 2
        requeue = jne + 6 + struct.unpack_from("<i", self.image.img, jne + 2)[0]
        self.assertIn(b"\xc7\x40\x0c" + struct.pack("<I", IMPACT_INITIALIZED_HASH), self.code(requeue, 0x50))
        self.assertIn(self.program_update("impact_initialize"), self.callers(self.end("HasFlag")))

    def test_mode_4_destroys_skip_the_component_callbacks(self):
        de = self.syms["spawn/DestroyEntity"]["rva"]
        site, = self.find_in(de, 0x200, rb"\x45\x0f\xb6\xc5\x49\x8b\xd6\x48\x8b\xce\xe8")
        core = self.rel32(site + 10)
        self.assertEqual(self.end("DestroyCore"), core)
        # cmp r13b, 4; je (skip) ... mov rax, [record+0x80]; call rax (the component's destroy callback)
        skip, = self.find_in(core, 0x200, rb"\x41\x80\xfd\x04\x74")
        cb, = self.find_in(core, 0x200, rb"\x48\x8b\x87\x80\x00\x00\x00\xff\xd0")
        self.assertLess(skip, cb)
        self.assertGreater(self.short_target(skip + 4), cb)
        mode4 = [s for s, op in self.calls[core] if op == 0xE8 and b"\x41\xb0\x04" in self.code(s - 0x10, 0x10)]
        self.assertEqual(1, len(mode4), [hex(s) for s in mode4])
        fn = self.function_of(mode4[0])
        self.assertEqual(self.end("Mode4Destroy"), fn)
        up = self.callers(fn)
        self.assertEqual(1, len(up), up)
        # its one caller walks the 32 x 0xB8 snapshot ring (add rdx, 0xb8; cmp rcx, 0x20)
        self.assertIn(b"\x48\x81\xc2\xb8\x00\x00\x00\x48\x83\xf9\x20", self.code(up[0], self.row_at(up[0])[1] - up[0]))
        for s, op in self.calls[de]:
            before = self.code(s - 0x18, 0x18)
            self.assertNotIn(b"\x41\xb0\x04", before, hex(s))
            self.assertNotIn(b"\x41\xb8\x04\x00\x00\x00", before, hex(s))


class ClientEnd(_Side):
    build = "client"


class ServerEnd(_Side):
    build = "server"


class ClientEndNew(_NewSide):
    build = "client_new"


class ServerEndNew(_NewSide):
    build = "server_new"


if __name__ == "__main__":
    unittest.main()

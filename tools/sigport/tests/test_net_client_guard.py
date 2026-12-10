# SPDX-License-Identifier: MIT
"""Read-only exact-build checks for kiln.net's guard on a Kiln client's create path (sigdb feature net.client_guard in
sigdb/symbols/{client,server}.d/net.json; docs/re/network.md "The guard on a Kiln client"). These tests never execute a
game binary.

The create reader looks the message's template up and hands it to a call (net/CreateTemplateCall). Two reader shapes:
  - client 26430625 / server 26430253: a template this game lacks falls into that call with r14 = 0 (the game crashed
    there before Kiln) and the GUID stays in xmm6. kiln.net drops the create at the call, on the call's failure branch.
  - since client 27054636 / server 27054986: the reader tests the template itself and drops a miss on its own branch
    (the line "[ecs%c] Could not find entity template '%k' ..." and an empty result); the GUID is kept in the reader's
    frame. kiln.net learns of that drop there (an observing mid hook) and drops the children at the call, as before.
net/CreateTemplateMiss names where a miss goes on each shape (the call itself on the first, the game's own branch since),
net/create.guid where the GUID is in the frame (the second shape only).

    KILN_NET_CLIENT_EXE=<read-only copy of enshrouded.exe 26430625> \\
    KILN_NET_CLIENT_EXE_27054636=... KILN_NET_CLIENT_EXE_27063612=... KILN_NET_CLIENT_EXE_27093864=... \\
    KILN_NET_SERVER_EXE=<read-only copy of enshrouded_server.exe 26430253> \\
    KILN_NET_SERVER_EXE_27054986=... KILN_NET_SERVER_EXE_27094742=... \\
        python3 -I -m unittest tools/sigport/tests/test_net_client_guard.py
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
from sigdb_check import Resolver, parse

ROOT = Path(__file__).resolve().parents[3]
FRAGMENT = {side: ROOT / f"sigdb/symbols/{side}.d/net.json" for side in ("server", "client")}
NATIVE = ROOT / "native/services/net/net.cpp"

# The reviewed places per build: the reader, its template call, where a miss goes, the frame's GUID (None: in xmm6).
OLD = {"call": 0x177, "miss": "call", "guid": None, "sources": []}
NEW = {"call": 0x1BA, "miss": 0x130, "guid": 0x10, "sources": [0xAC, 0xDD, 0x15B, 0x16B, 0x173]}
BUILDS = {
    "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77": ("client", 26430625, "KILN_NET_CLIENT_EXE", 0x961B90, OLD),
    "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c": ("client", 27054636, "KILN_NET_CLIENT_EXE_27054636", 0x9682D0, NEW),
    "20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d": ("client", 27063612, "KILN_NET_CLIENT_EXE_27063612", 0x968240, NEW),
    "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33": ("client", 27093864, "KILN_NET_CLIENT_EXE_27093864", 0x968340, NEW),
    "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2": ("server", 26430253, "KILN_NET_SERVER_EXE", 0x5FD6E0, OLD),
    "d6037fd60049a7f4a596f8d5015441e27ffa8d607893ed57231d8cb1c08a3605": ("server", 27054986, "KILN_NET_SERVER_EXE_27054986", 0x6012F0, NEW),
    "3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956": ("server", 27094742, "KILN_NET_SERVER_EXE_27094742", 0x601250, NEW),
}
# The call's failure branch, where a refused create resumes (call + 0x11): the result is zeroed (xmm6) and the entries
# the call's argument set up are freed (the list at [rsp+0x40], its count at [rsp+0x68], entries from [rsp+0x48]).
FAILURE_BRANCH = bytes.fromhex("48 8b 4c 24 40 0f 57 f6 48 85 c9 74")


class Definitions(unittest.TestCase):
    """What needs no exe: the definitions' shape."""

    def setUp(self):
        self.docs = {side: json.loads(path.read_text()) for side, path in FRAGMENT.items()}

    def test_the_guard_needs_where_a_miss_goes_on_both_sides(self):
        client, server = self.docs["client"], self.docs["server"]
        self.assertNotIn("extends", client)  # client.d/net.json stands alone
        self.assertEqual({"net/CreateTemplateCall", "net/CreateEntityReader", "@net.create_fields", "@net.create_guard_shape",
                          "net/CreateTemplateMiss"}, set(client["features"]["net.client_guard"]["symbols"]))
        # the server exe's reader runs the guard in a lab (lab_selftest): the same miss site there
        self.assertEqual({"net/CreateTemplateCall", "@net.create_fields", "net/CreateTemplateMiss"},
                         set(server["features"]["net.client_guard"]["symbols"]))
        for doc in (client, server):
            # net/create.guid is the newer readers' only: the older keep the GUID in xmm6, so no feature needs it
            self.assertEqual({"net/create.entity", "net/create.parent"}, set(doc["features"]["net.client_guard"]["constants"]))
            self.assertNotIn("net/create.guid", doc.get("constants", {}))

    def test_one_strategy_per_reader_shape(self):
        for side, doc in self.docs.items():
            old, new = doc["symbols"]["net/CreateTemplateMiss"]["find"]
            for strategy in (old, new):
                self.assertEqual("net/CreateEntityReader", strategy["scope"]["symbol"], side)
                self.assertLessEqual(strategy["scope"]["size"], 512, side)
            # the older reader: from the GUID's load into xmm6 to the call, which is where a miss goes (it falls in
            # with r14 = 0): the pattern ends with that call and the offset names it
            _, holes, length = parse(old["pattern"])
            self.assertTrue(old["pattern"].startswith("0F 10 71 0C "), side)  # movups xmm6, [rcx+0xc]
            self.assertIn("45 33 E4 4D 8B F4 ", old["pattern"])  # xor r12d, r12d; mov r14, r12
            self.assertEqual(length - 5, old["offset"], side)
            self.assertTrue(old["pattern"].endswith("E8 ?? ?? ?? ??"), side)
            self.assertEqual([], holes, side)
            # the newer: from the GUID's load into the frame (net/create.guid) to the game's own branch for a miss
            _, holes, _ = parse(new["pattern"])
            self.assertEqual([("net/create.guid", "d8")], [h[:2] for h in holes], side)
            self.assertTrue(new["pattern"].startswith("0F 10 41 0C "), side)  # movups xmm0, [rcx+0xc]

    def test_the_guard_shape_holds_on_every_reader(self):
        # what the guard's drop assumes of every reader: the failure branch it resumes at, after the call
        probe = self.docs["client"]["symbols"]["@net.create_guard_shape"]["find"]
        for strategy in probe:
            self.assertEqual("net/CreateTemplateCall", strategy["scope"]["symbol"])
            self.assertNotIn("{", strategy["pattern"])

    def test_kiln_net_hooks_the_game_drop_only_where_it_is_not_the_call(self):
        # the miss and the call are kiln.gate.functions taps of net.createEntityReader (templateMiss, templateCall); the
        # miss tap is subscribed only where it is not the call (client 26430625's reader falls into the call on a miss)
        source = NATIVE.read_text(encoding="utf-8")
        for needle in ("const uintptr_t miss = gf::net::createEntityReader::tap_templateMiss::address();",
                       "miss == call || (s.create_miss = gf::net::createEntityReader::tap_templateMiss::observe(",
                       'cst("net/create.guid", &L.create_guid)', "&on_create_game_drop"):
            self.assertTrue(needle in source, f"{NATIVE.name} lacks {needle}")


class Build(unittest.TestCase):
    sha = None

    @classmethod
    def setUpClass(cls):
        if cls.sha is None:
            raise unittest.SkipTest("base class")
        cls.side, cls.steam, env, cls.reader, cls.shape = BUILDS[cls.sha]
        exe = os.environ.get(env)
        if not exe:
            raise unittest.SkipTest(f"set {env} to a read-only copy of the {cls.side} exe {cls.steam} ({cls.sha[:8]})")
        cls.exe = Path(exe)
        cls.image = Image(cls.exe)
        cls.doc = json.loads(FRAGMENT[cls.side].read_text())
        cls.syms, cls.consts, cls.features = Resolver(cls.image, cls.doc).run()
        cls.call = cls.reader + cls.shape["call"]
        cls.miss = cls.call if cls.shape["miss"] == "call" else cls.reader + cls.shape["miss"]

    def scan(self, pattern, lo, hi):
        rx = parse(pattern)[0]
        return [m.start() for m in rx.finditer(self.image.img, lo, hi)]

    def test_exact_build(self):
        self.assertEqual(self.sha, hashlib.sha256(self.exe.read_bytes()).hexdigest())

    def test_the_guard_resolves_at_the_reviewed_places(self):
        self.assertTrue(self.features["net.client_guard"])
        self.assertEqual(self.reader, self.syms["net/CreateEntityReader"]["rva"])
        self.assertEqual(self.call, self.syms["net/CreateTemplateCall"]["rva"])
        self.assertEqual(self.miss, self.syms["net/CreateTemplateMiss"]["rva"])
        if self.side == "client":
            self.assertTrue(self.syms["@net.create_guard_shape"]["ok"])
        if self.shape["guid"] is None:
            self.assertNotIn("net/create.guid", self.consts)
        else:
            self.assertEqual(self.shape["guid"], self.consts["net/create.guid"]["value"])

    def test_a_refused_create_resumes_on_the_failure_branch(self):
        img = self.image.img
        self.assertEqual(0xE8, img[self.call])
        # mov r9, [rax]; test r9, r9; jne found: what comes after is the branch for "nothing returned"
        self.assertEqual(bytes.fromhex("4c 8b 08 4d 85 c9 0f 85"), bytes(img[self.call + 5:self.call + 13]))
        self.assertEqual(FAILURE_BRANCH, bytes(img[self.call + 0x11:self.call + 0x11 + len(FAILURE_BRANCH)]))
        # the found template reaches the call in r14: mov [rbp-0x50], r14 into the argument block at rbp-0x60
        self.assertEqual(bytes.fromhex("4c 89 75 b0 48 8d 55 a0"), bytes(img[self.call - 24:self.call - 16]))

    def test_the_guid_is_where_the_guard_reads_it(self):
        from capstone import Cs, CS_ARCH_X86, CS_MODE_64
        from capstone.x86 import X86_REG_XMM6
        img = self.image.img
        md = Cs(CS_ARCH_X86, CS_MODE_64)
        md.detail = True
        if self.shape["guid"] is None:
            # movups xmm6, [rcx+0xc], then nothing on the way to the call writes xmm6 (a miss falls into it)
            load = self.scan("0F 10 71 0C 89 85", self.reader, self.call)
            self.assertEqual(1, len(load))
            writes = []
            for ins in md.disasm(bytes(img[load[0]:self.call]), load[0]):
                if ins.address != load[0] and X86_REG_XMM6 in ins.regs_access()[1]:
                    writes.append(hex(ins.address))
            self.assertEqual([], writes, "xmm6 is written between the GUID's load and the call")
            return
        guid = self.shape["guid"]
        # movups xmm0, [rcx+0xc]; ...; movdqa [rbp+guid], xmm0
        self.assertEqual(1, len(self.scan(f"0F 10 41 0C 89 85 ?? ?? ?? ?? 66 0F 7F 45 {guid:02X}", self.reader, self.miss)))

    def test_a_miss_goes_where_the_guard_learns_of_it(self):
        if self.shape["miss"] == "call":
            # the miss merge: xor r12d, r12d; mov r14, r12, then into the call with that r14
            self.assertEqual(1, len(self.scan("45 33 E4 4D 8B F4 48 8D 4D", self.reader, self.call)))
            return
        img = self.image.img
        # every branch of the reader that lands on the game's branch is one of the lookup's misses (an empty table, an
        # empty bucket, an index past the end, a null slot, a null template), and the loop's exit falls into it
        sources = []
        for i in range(self.reader, self.reader + 0x800):
            if img[i] == 0x0F and 0x80 <= img[i + 1] <= 0x8F and i + 6 + struct.unpack_from("<i", img, i + 2)[0] == self.miss:
                sources.append(i - self.reader)
            elif 0x70 <= img[i] <= 0x7F and img[i - 1] != 0x0F and i + 2 + struct.unpack_from("<b", img, i + 1)[0] == self.miss:
                sources.append(i - self.reader)
        self.assertEqual(self.shape["sources"], sources)
        self.assertEqual(bytes.fromhex("f6 c2 01 75"), bytes(img[self.miss - 5:self.miss - 1]))  # test dl, 1; jne loop
        # the branch picks the line's world letter, then logs the line naming the frame's GUID and returns empty
        self.assertEqual(bytes.fromhex("0f b6 8e"), bytes(img[self.miss:self.miss + 3]))
        self.assertEqual(bytes.fromhex("b0 3f e9"), bytes(img[self.miss + 0x21:self.miss + 0x24]))  # mov al, '?'; jmp tail
        tail = self.miss + 0x23 + 5 + struct.unpack_from("<i", img, self.miss + 0x24)[0]
        body = bytes(img[tail:tail + 0x100])
        lea = re.search(rb"\x4c\x8d\x0d(....)", body, re.S)  # lea r9, [rip+text]
        text_at = tail + lea.start() + 7 + struct.unpack_from("<i", lea.group(1))[0]
        line = bytes(img[text_at:text_at + 96])
        self.assertTrue(line.startswith(b"[ecs%c] Could not find entity template '%k'"), line)
        self.assertIn(bytes.fromhex(f"48 8d 45 {self.shape['guid']:02x}"), body)  # lea rax, [rbp+guid]: the '%k'
        self.assertIn(bytes.fromhex("0f 57 c0 0f 11 07"), body)  # xorps xmm0, xmm0; movups [rdi], xmm0: empty result

    def test_no_branch_lands_inside_the_patched_bytes(self):
        # kiln.hooks writes a 5-byte jmp over each mid site, or 14 bytes when no memory is near the exe: no rel32 call,
        # jmp or jcc anywhere in .text, and no rel8 branch of the reader, may target a byte after the first of those 14
        img, text, base = self.image.img, self.image.text, self.image.text_va
        windows = [(site + 1, site + 14) for site in {self.call, self.miss}]
        bad = []
        for m in re.finditer(rb"[\xe8\xe9]", text):
            i = m.start()
            if i + 5 <= len(text):
                tgt = base + i + 5 + struct.unpack_from("<i", text, i + 1)[0]
                bad += [(base + i, tgt) for a, b in windows if a <= tgt < b]
        for m in re.finditer(rb"\x0f[\x80-\x8f]", text):
            i = m.start()
            if i + 6 <= len(text):
                tgt = base + i + 6 + struct.unpack_from("<i", text, i + 2)[0]
                bad += [(base + i, tgt) for a, b in windows if a <= tgt < b]
        for i in range(self.reader, self.reader + 0x800):
            if 0x70 <= img[i] <= 0x7F or img[i] == 0xEB:
                tgt = i + 2 + struct.unpack_from("<b", img, i + 1)[0]
                bad += [(i, tgt) for a, b in windows if a <= tgt < b and img[i - 1] != 0x0F]
        self.assertEqual([], [(hex(a), hex(t)) for a, t in bad])


class Client26430625(Build):
    sha = "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77"


class Client27054636(Build):
    sha = "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c"


class Client27063612(Build):
    sha = "20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d"


class Client27093864(Build):
    sha = "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33"


class Server26430253(Build):
    sha = "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2"


class Server27054986(Build):
    sha = "d6037fd60049a7f4a596f8d5015441e27ffa8d607893ed57231d8cb1c08a3605"


class Server27094742(Build):
    sha = "3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956"


del Build

if __name__ == "__main__":
    unittest.main()

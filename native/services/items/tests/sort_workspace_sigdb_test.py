#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""kiln#258 (based on sdfox945's prototype): items.sort_workspace_growth (sigdb server.d/items.json, shared with the
client) on static copies of the game's exes (read, never run). Every exe given must be one of the measured builds:
client 27093864 / 27234833, dedicated server 27094742 / 27235125.

What it pins, on each: the feature resolves with the layout kiln.items checks (sort_workspace.h resolve_layout: the
page links at rbp-0x48 with inline room for 16, the stacks at rbp+0x280 with room for 128, the input links at rbp+0x150
with room for 32 and no allocator, the {data, count, capacity, grow, allocator} header, allocator tag 1, alignment 16,
slots +8 and +0x10); the links' grow (the handler's push: grow word called with r8b = 1, a failure jumps to the sort's
OOM branch) is the instruction the server trace saw fail at the 17th page; the cleanup resizes both to 0 and clears
their allocator words; the two resizes allocate through the captured helper and free through the other; and a changed
byte at each site turns the feature off.

    python3 -I sort_workspace_sigdb_test.py --exe <enshrouded.exe | enshrouded_server.exe> [--exe ...]
"""
import argparse
import copy
import hashlib
from pathlib import Path
import struct
import sys
sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'tools/sigport'))
from peimg import Image  # noqa: E402
from sides import compose  # noqa: E402
from sigdb_check import Resolver  # noqa: E402

checks = 0
FEATURE = 'items.sort_workspace_growth'
# sha256 -> (name, side, {symbol: rva})
BUILDS = {
    '12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33': ('client 27093864', 'client', {
        'gameplay/InventorySort': 0x403390, 'items/SortTxReady': 0x403659}),
    '598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6': ('client 27234833', 'client', {
        'gameplay/InventorySort': 0x4034f0, 'items/SortTxReady': 0x4037b9}),
    '3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956': ('server 27094742', 'server', {
        'gameplay/InventorySort': 0x1a25e0, 'items/SortTxReady': 0x1a28a9, 'items/SortLinksResize': 0x1a61a0,
        'items/SortStacksResize': 0x1a68e0}),
    '41bef0566eefafc2c40e44d40d3c95249c718958f11a4677980a063e9fa35ea3': ('server 27235125', 'server', {
        'gameplay/InventorySort': 0x1a25d0, 'items/SortTxReady': 0x1a2899, 'items/SortLinksResize': 0x1a6190,
        'items/SortStacksResize': 0x1a68d0, 'items/SortWorkspaceAlloc': 0x54a000, 'items/SortWorkspaceFree': 0x55fda0}),
}
EXPECT = {
    'items/sort.pages': 0xb8, 'items/sort.tx': 0xeb0,
    'items/sort_ws.links_count': 0xc0, 'items/sort_ws.links_cap': 0xc8, 'items/sort_ws.links_grow': 0xd0,
    'items/sort_ws.links_alloc': 0xd8, 'items/sort_ws.links_inline': 0xe0, 'items/sort_ws.links_inline_cap': 0x10,
    'items/sort_ws.stacks': 0x280, 'items/sort_ws.stacks_count': 0x288, 'items/sort_ws.stacks_cap': 0x290,
    'items/sort_ws.stacks_grow': 0x298, 'items/sort_ws.stacks_alloc': 0x2a0, 'items/sort_ws.stacks_inline': 0x2a8,
    'items/sort_ws.stacks_inline_cap': 0x80,
    'items/sort_ws.links_in': 0x150, 'items/sort_ws.links_in_count': 0x158, 'items/sort_ws.links_in_cap': 0x160,
    'items/sort_ws.links_in_alloc': 0x170, 'items/sort_ws.links_in_inline': 0x178, 'items/sort_ws.links_in_inline_cap': 0x20,
    'items/sort_ws.vec_count': 8, 'items/sort_ws.vec_cap': 0x10, 'items/sort_ws.vec_alloc': 0x20,
    'items/sort_ws.alloc_tag': 1, 'items/sort_ws.alloc_align': 0x10, 'items/sort_ws.alloc_slot': 8,
    'items/sort_ws.free_slot': 0x10,
}


def check(ok, text):
    global checks
    checks += 1
    if not ok:
        raise AssertionError(text)
    print('PASS ' + text, flush=True)


def doc_for(side):
    symbols, constants, feature = {}, {}, None
    for name, doc, _ in compose(side):
        symbols.update(copy.deepcopy(doc.get('symbols', {})))
        constants.update(copy.deepcopy(doc.get('constants', {})))
        if name == 'items.json':
            feature = doc['features'][FEATURE]
    return {'symbols': symbols, 'constants': constants,
            'features': {FEATURE: {'symbols': list(feature['symbols']), 'constants': list(feature['constants'])}}}


def rel(raw, at):
    return at + 5 + struct.unpack_from('<i', raw, at + 1)[0]


def find_one(raw, lo, hi, needle):
    at = raw.find(needle, lo, hi)
    return at if at >= 0 and raw.find(needle, at + 1, hi) < 0 else -1


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument('--exe', action='append', required=True)
    args = args.parse_args()
    for exe in args.exe:
        data = Path(exe).read_bytes()
        sha = hashlib.sha256(data).hexdigest()
        check(sha in BUILDS, f'{exe}: a measured build')
        label, side, rvas = BUILDS[sha]
        image = Image(Path(exe))
        doc = doc_for(side)
        found, consts, features = Resolver(image, doc).run()
        check(features[FEATURE], f'{label}: {FEATURE} resolves')
        for name, rva in rvas.items():
            check(found[name]['ok'] and found[name]['rva'] == rva, f'{label}: {name} = {rva:#x}')
        for name, value in EXPECT.items():
            check(consts[name]['ok'] and consts[name]['value'] == value, f'{label}: {name} = {value:#x}')
        raw = image.img
        sort, ready = rvas['gameplay/InventorySort'], rvas['items/SortTxReady']
        links_resize, stacks_resize = found['items/SortLinksResize']['rva'], found['items/SortStacksResize']['rva']
        alloc, free = found['items/SortWorkspaceAlloc']['rva'], found['items/SortWorkspaceFree']['rva']

        # the push of a page link: count+1 > capacity calls the grow word with rcx = the links, r8b = 1 (fallible),
        # and a null grow word or a failed grow jumps to the same branch: the sort's OOM report (the server trace's
        # "validTargetLinks OOM branch")
        push = find_one(raw, sort, sort + 0x600, bytes.fromhex('488B4DC0488D5101483B55C8'))
        check(push > 0, f'{label}: the page push compares count+1 with the links capacity (rbp-0x40, rbp-0x38)')
        tail = raw[push + 0x0c:push + 0x0c + 35]
        check(tail[:2] == bytes.fromhex('7625') and tail[2:6] == bytes.fromhex('488B45D0') and tail[6:9] == bytes.fromhex('4885C0')
              and tail[9:11] == bytes.fromhex('0F84') and tail[15:18] == bytes.fromhex('48F7DA')
              and tail[18:22] == bytes.fromhex('488D4DB8') and tail[22:25] == bytes.fromhex('41B001')
              and tail[25:27] == bytes.fromhex('FFD0') and tail[27:29] == bytes.fromhex('84C0') and tail[29:31] == bytes.fromhex('0F84'),
              f'{label}: past the capacity the grow word (rbp-0x30) is called on rbp-0x48 with r8b = 1')
        oom_a = push + 0x0c + 15 + struct.unpack_from('<i', raw, push + 0x0c + 11)[0]
        oom_b = push + 0x0c + 35 + struct.unpack_from('<i', raw, push + 0x0c + 31)[0]
        check(oom_a == oom_b, f'{label}: a missing grow word and a failed grow take one branch ({oom_a:#x})')
        # the links' grow word is a thunk into SortLinksResize (doubling the capacity, then the resize)
        grow_lea = find_one(raw, sort, ready, bytes.fromhex('488D45E0488945B8488D05'))
        check(grow_lea > 0, f'{label}: the handler builds the links (lea rax,[rbp-0x20]; mov [rbp-0x48],rax; lea rax,grow)')
        grow = grow_lea + 15 + struct.unpack_from('<i', raw, grow_lea + 11)[0]
        thunk = raw[grow:grow + 0x50]
        jmp = thunk.find(bytes.fromhex('450FB6C1E9'))
        check(jmp > 0 and grow + jmp + 9 + struct.unpack_from('<i', raw, grow + jmp + 5)[0] == links_resize,
              f'{label}: the links grow word ({grow:#x}) doubles the capacity and jumps to SortLinksResize')
        # without a tagged allocator a fallible grow returns 0 (the bug); with one it calls SortWorkspaceAlloc
        body = raw[links_resize:links_resize + 0x1a0]
        no_alloc = body.find(bytes.fromhex('488B4120488BC84883E1FE750B4584C0'))
        check(no_alloc > 0 and body[no_alloc + 16:no_alloc + 18] == bytes.fromhex('0F84') and
              body[no_alloc + 22:no_alloc + 24] == bytes.fromhex('EB39'),
              f'{label}: SortLinksResize: an empty allocator word fails a fallible grow')
        check(rel(raw, links_resize + body.find(bytes.fromhex('C644245000E8')) + 5) == alloc,
              f'{label}: SortLinksResize allocates through SortWorkspaceAlloc')
        # SortWorkspaceAlloc / Free: the allocator's table slots +8 and +0x10
        check(raw[alloc:alloc + 0x1a].find(bytes.fromhex('4D8B510841B10441FFD2')) > 0, f'{label}: SortWorkspaceAlloc calls [table+8]')
        check(raw[free:free + 10] == bytes.fromhex('488B014533C048FF6010'), f'{label}: SortWorkspaceFree jumps to [table+0x10]')
        # SortTxReady reads the input links' count first: the hook sees the count the handler loops over
        check(raw[ready:ready + 7] == bytes.fromhex('488B8D58010000'), f'{label}: SortTxReady: mov rcx,[rbp+0x158] (the input links)')
        # the cleanup: resize both to 0 (rdx = 0, r8 = 0) and clear their allocator and grow words
        clean = find_one(raw, ready, sort + 0xa80, bytes.fromhex('488D4DB8E8'))
        check(clean > 0 and rel(raw, clean + 4) == links_resize and raw[clean - 19:clean - 16] == bytes.fromhex('4533C0') and
              raw[clean - 9:clean - 7] == bytes.fromhex('33D2'),
              f'{label}: the cleanup resizes the links to 0 (xor r8d,r8d; xor edx,edx) with SortLinksResize')
        check(raw[clean + 9:clean + 30] == bytes.fromhex('4533C048895DD833D248895DD0488D8D80020000E8') and
              rel(raw, clean + 29) == stacks_resize,
              f'{label}: then clears the links\' allocator and grow words and resizes the stacks with SortStacksResize')
        # a changed byte at each site turns the feature off
        # (a literal byte of each probe; the tag's capture has four votes, so a changed one disagrees)
        for at in (ready + 1, grow_lea + 2, clean + 2, links_resize + body.find(bytes.fromhex('A801')) + 1, alloc + 19, free + 8):
            altered = copy.copy(image)
            b = bytearray(raw)
            b[at] ^= 0x01
            altered.img = bytes(b)
            check(not Resolver(altered, doc).run()[2][FEATURE], f'{label}: a changed byte at {at:#x} turns {FEATURE} off')
    print(f'sort workspace sigdb: {checks} passed, 0 failed')


if __name__ == '__main__':
    main()

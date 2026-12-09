#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""GitHub #211: qualify crafting.altar_sources (sigdb server.d/ and client.d/altar-sources.json) on static copies of
servers (26430253, 27054986, 27094742) and client (27093864): read-only, never run.

What it pins:
- altar/WorkshopCheck in handle_crafting_events: reads [rax + altar/recipe.workshop] (0x24), compares against
  altar/workshop.altar (0xb326e042) and altar/workshop.flame (0x6f7d5d2f), and checks CanExtendBase (bit 0x10)
- items/RecipeApply and rules/RecipePaid calling rules/InventoryPay (the CraftRecipe -> RecipeApply -> InventoryPay path)
- on client 27093864: CraftPreviewReturn (dry-run items/RecipeApply), RecipePayAlt, UiAvailableCount, AvailableListRet
- a changed byte at altar/WorkshopCheck or rules/RecipePaid disables crafting.altar_sources."""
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
from sides import merged  # noqa: E402
from sigdb_check import Resolver  # noqa: E402

checks = 0
WS_ALTAR = 0xb326e042
WS_FLAME = 0x6f7d5d2f
SERVERS = {
    'f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2': (26430253, 0x8aff9, 0x19a1d0, 0x19a28c, 0x199c80),
    'd6037fd60049a7f4a596f8d5015441e27ffa8d607893ed57231d8cb1c08a3605': (27054986, 0x8bedb, 0x19d550, 0x19d60c, 0x19d000),
    '3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956': (27094742, 0x8bedb, 0x19d550, 0x19d60c, 0x19d000),
}
CLIENTS = {
    '12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33': (
        27093864, 0x27b77b, 0x3fe340, 0x3fe3fc, 0x3fddf0, 0x2c0fa9, 0xd52200, 0xc00025
    ),
}


def check(ok, text):
    global checks
    checks += 1
    if not ok:
        raise AssertionError(text)
    print('PASS ' + text, flush=True)


def rel(raw, at):
    return at + 5 + struct.unpack_from('<i', raw, at + 1)[0]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--server', action='append', default=[], help='server exe (26430253, 27054986 or 27094742)')
    p.add_argument('--client', action='append', default=[], help='client exe (27093864)')
    args = p.parse_args()
    check(bool(args.server or args.client), 'at least one exe supplied')

    srv_doc = merged(ROOT / 'sigdb/symbols/server.json')
    cli_doc = merged(ROOT / 'sigdb/symbols/client.json')

    for path in map(Path, args.server):
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        check(sha in SERVERS, f'server identity ({sha[:8]})')
        build, ws_chk, apply_fn, paid, inv_pay = SERVERS[sha]
        img = Image(path)
        raw = img.img
        found, consts, feats = Resolver(img, srv_doc).run()
        check(feats['crafting.altar_sources'], f'server {build}: crafting.altar_sources resolves')
        check(found['altar/WorkshopCheck']['ok'] and found['altar/WorkshopCheck']['rva'] == ws_chk,
              f'server {build}: altar/WorkshopCheck = {ws_chk:#x}')
        check(consts['altar/recipe.workshop']['value'] == 0x24 and
              consts['altar/workshop.altar']['value'] == WS_ALTAR and
              consts['altar/workshop.flame']['value'] == WS_FLAME,
              f'server {build}: workshop offset 0x24, altar {WS_ALTAR:#x}, flame {WS_FLAME:#x}')
        check(found['items/RecipeApply']['rva'] == apply_fn and found['rules/RecipePaid']['rva'] == paid and
              found['rules/InventoryPay']['rva'] == inv_pay and raw[paid - 5] == 0xE8 and rel(raw, paid - 5) == inv_pay,
              f'server {build}: RecipeApply ({apply_fn:#x}) -> RecipePaid ({paid:#x}) calls InventoryPay ({inv_pay:#x})')
        for off in (ws_chk + 3, paid - 5):
            alt = copy.copy(img)
            b = bytearray(raw)
            b[off] = 0x90
            alt.img = bytes(b)
            alt.text = alt.img[alt.text_va:alt.text_va + len(img.text)]
            _, _, af = Resolver(alt, srv_doc).run()
            check(not af['crafting.altar_sources'], f'server {build}: changed byte at {off:#x} disables crafting.altar_sources')

    for path in map(Path, args.client):
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        check(sha in CLIENTS, f'client identity ({sha[:8]})')
        build, ws_chk, apply_fn, paid, inv_pay, preview_ret, avail_fn, list_ret = CLIENTS[sha]
        img = Image(path)
        raw = img.img
        found, consts, feats = Resolver(img, cli_doc).run()
        check(feats['crafting.altar_sources'], f'client {build}: crafting.altar_sources resolves')
        check(found['altar/WorkshopCheck']['ok'] and found['altar/WorkshopCheck']['rva'] == ws_chk,
              f'client {build}: altar/WorkshopCheck = {ws_chk:#x}')
        check(consts['altar/recipe.workshop']['value'] == 0x24 and
              consts['altar/workshop.altar']['value'] == WS_ALTAR and
              consts['altar/workshop.flame']['value'] == WS_FLAME,
              f'client {build}: workshop offset 0x24, altar {WS_ALTAR:#x}, flame {WS_FLAME:#x}')
        check(found['items/RecipeApply']['rva'] == apply_fn and found['rules/RecipePaid']['rva'] == paid and
              found['rules/InventoryPay']['rva'] == inv_pay and raw[paid - 5] == 0xE8 and rel(raw, paid - 5) == inv_pay,
              f'client {build}: RecipeApply ({apply_fn:#x}) -> RecipePaid ({paid:#x}) calls InventoryPay ({inv_pay:#x})')
        check(found['stations/client.CraftPreviewReturn']['rva'] == preview_ret and
              raw[preview_ret - 5] == 0xE8 and rel(raw, preview_ret - 5) == apply_fn,
              f'client {build}: CraftPreviewReturn ({preview_ret:#x}) follows call to RecipeApply ({apply_fn:#x})')
        check(found['stations/client.UiAvailableCount']['rva'] == avail_fn and
              found['stations/client.AvailableListRet']['rva'] == list_ret and
              raw[list_ret - 5] == 0xE8 and rel(raw, list_ret - 5) == avail_fn,
              f'client {build}: AvailableListRet ({list_ret:#x}) follows call to UiAvailableCount ({avail_fn:#x})')
        for off in (ws_chk + 3, preview_ret - 5):
            alt = copy.copy(img)
            b = bytearray(raw)
            b[off] = 0x90
            alt.img = bytes(b)
            alt.text = alt.img[alt.text_va:alt.text_va + len(img.text)]
            _, _, af = Resolver(alt, cli_doc).run()
            check(not af['crafting.altar_sources'], f'client {build}: changed byte at {off:#x} disables crafting.altar_sources')

    print(f'altar sources sigdb: {checks} passed, 0 failed')


if __name__ == '__main__':
    main()

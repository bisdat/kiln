#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""GitHub #210: qualify crafting.gem_sources (sigdb server.d/ and client.d/gem-sources.json) on static copies of
server 27094742 (3eda8e4e) / 27054986 (d6037fd6), client 27093864 (12360f80), and optionally older server 26430253
(f0d824be, where crafting.gem_sources must stay off because 26430253 called PayMaterial directly): read-only, never run.

What it pins:
- gems/PayLines (entry + zero-cost fast path + 24-byte cost line + world/CurrentEntityId + InventoryPay call + 0x16 tail)
- gems/PaySlot == gems/PayLines + 0x8c calling rules/InventoryPay
- gems/SlotCostCall, gems/UnslotCostCall, and gems/UpgradeCostCall calling gems/PayLines
- gems/GemAction's transaction setup sets stock mode 2 (0x204), PlayerBasesSystemServer, player position, and zero Fuel
- on client 27093864: ui/GemForgeAffordSlot and ui/GemForgeAffordUpgrade right after calls to stations/client.UiAvailableCount
- a changed byte in gems/PayLines or at either client price test disables crafting.gem_sources."""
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
SERVERS_NEW = {
    'd6037fd60049a7f4a596f8d5015441e27ffa8d607893ed57231d8cb1c08a3605': (27054986, 0x149360, 0x1493ec, 0x19d000, 0x1474a0),
    '3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956': (27094742, 0x149360, 0x1493ec, 0x19d000, 0x1474a0),
}
SERVER_OLD = 'f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2'
CLIENTS_NEW = {
    '12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33': (
        27093864, 0x38c020, 0x38c0ac, 0x3fddf0, 0x38a130, 0xd3c600, 0xd3caf9, 0xd3ce19, 0xd52200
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


def slim_doc(full_doc, feat_name, extra_syms):
    need = set(full_doc['features'][feat_name]['symbols']) | set(extra_syms)
    changed = True
    while changed:
        changed = False
        for name in list(need):
            defn = full_doc['symbols'].get(name)
            if not defn:
                continue
            for f in defn.get('find', []):
                sc = f.get('scope', {}).get('symbol')
                if sc and sc not in need:
                    need.add(sc)
                    changed = True
    syms = {k: copy.deepcopy(full_doc['symbols'][k]) for k in need if k in full_doc['symbols']}
    return {'symbols': syms, 'constants': {}, 'features': {feat_name: {'symbols': list(full_doc['features'][feat_name]['symbols']), 'constants': []}}}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--server', action='append', default=[], help='server 27054986 or 27094742 exe')
    p.add_argument('--server-old', help='older server 26430253 exe (must keep crafting.gem_sources off)')
    p.add_argument('--client', action='append', default=[], help='client 27093864 exe')
    args = p.parse_args()
    check(bool(args.server or args.client or args.server_old), 'at least one exe supplied')

    srv_doc = merged(ROOT / 'sigdb/symbols/server.json')
    cli_doc = merged(ROOT / 'sigdb/symbols/client.json')
    srv_mut = slim_doc(srv_doc, 'crafting.gem_sources', ['rules/UpgradeStoragePaid', 'gems/SlotCostCall', 'gems/UnslotCostCall', 'gems/UpgradeCostCall'])
    cli_mut = slim_doc(cli_doc, 'crafting.gem_sources', ['rules/UpgradeStoragePaid', 'gems/SlotCostCall', 'gems/UnslotCostCall', 'gems/UpgradeCostCall', '@ui/GemForgeActions.call'])

    for path in map(Path, args.server):
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        check(sha in SERVERS_NEW, f'server identity ({sha[:8]})')
        build, pay_lines, pay_slot, inv_pay, gem_action = SERVERS_NEW[sha]
        img = Image(path)
        raw = img.img
        found, _, feats = Resolver(img, srv_doc).run()
        check(feats['crafting.gem_sources'], f'server {build}: crafting.gem_sources resolves')
        check(found['gems/PayLines']['ok'] and found['gems/PayLines']['rva'] == pay_lines,
              f'server {build}: gems/PayLines = {pay_lines:#x}')
        check(found['gems/PaySlot']['ok'] and found['gems/PaySlot']['rva'] == pay_slot and pay_slot == pay_lines + 0x8c,
              f'server {build}: gems/PaySlot = {pay_slot:#x} (PayLines + 0x8c)')
        check(found['rules/InventoryPay']['rva'] == inv_pay and raw[pay_slot] == 0xE8 and rel(raw, pay_slot) == inv_pay,
              f'server {build}: gems/PaySlot calls rules/InventoryPay ({inv_pay:#x})')
        check(found['gems/GemAction']['rva'] == gem_action, f'server {build}: gems/GemAction = {gem_action:#x}')
        # GemAction opens stock mode 2 (mov word [rsp+0x70], 0x204) with zeroed Fuel accessor (movdqa [rbp-0x20], xmm0)
        body = raw[gem_action:gem_action + 0x200]
        check(bytes.fromhex('66C74424700402') in body and bytes.fromhex('660F7F45E0') in body,
              f'server {build}: GemAction sets stock mode 2 (0x204) and zero Fuel accessor')
        check(Resolver(img, srv_mut).run()[2]['crafting.gem_sources'], f'server {build}: slim mutation baseline resolves')
        # A changed byte in gems/PayLines disables crafting.gem_sources
        for off in (pay_lines + 0x21, pay_slot):
            alt = copy.copy(img)
            b = bytearray(raw)
            b[off] = 0x90
            alt.img = bytes(b)
            alt.text = alt.img[alt.text_va:alt.text_va + len(img.text)]
            _, _, af = Resolver(alt, srv_mut).run()
            check(not af['crafting.gem_sources'], f'server {build}: changed byte at {off:#x} disables crafting.gem_sources')

    if args.server_old:
        path = Path(args.server_old)
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        check(sha == SERVER_OLD, f'older server identity ({sha[:8]} == 26430253)')
        img = Image(path)
        found, _, feats = Resolver(img, srv_doc).run()
        check(not feats['crafting.gem_sources'] and not found['gems/PayLines']['ok'],
              'server 26430253: crafting.gem_sources stays off (PayMaterial build, no PayLines)')

    for path in map(Path, args.client):
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        check(sha in CLIENTS_NEW, f'client identity ({sha[:8]})')
        build, pay_lines, pay_slot, inv_pay, gem_action, actions, afford_slot, afford_upg, avail = CLIENTS_NEW[sha]
        img = Image(path)
        raw = img.img
        found, _, feats = Resolver(img, cli_doc).run()
        check(feats['crafting.gem_sources'], f'client {build}: crafting.gem_sources resolves')
        check(feats['ui.gemforge.sources'], f'client {build}: ui.gemforge.sources still resolves')
        check(found['gems/PayLines']['ok'] and found['gems/PayLines']['rva'] == pay_lines,
              f'client {build}: gems/PayLines = {pay_lines:#x}')
        check(found['gems/PaySlot']['ok'] and found['gems/PaySlot']['rva'] == pay_slot and pay_slot == pay_lines + 0x8c,
              f'client {build}: gems/PaySlot = {pay_slot:#x} (PayLines + 0x8c)')
        check(found['rules/InventoryPay']['rva'] == inv_pay and raw[pay_slot] == 0xE8 and rel(raw, pay_slot) == inv_pay,
              f'client {build}: gems/PaySlot calls rules/InventoryPay ({inv_pay:#x})')
        check(found['gems/GemAction']['rva'] == gem_action, f'client {build}: gems/GemAction = {gem_action:#x}')
        check(found['ui/GemForgeActions']['rva'] == actions and
              found['ui/GemForgeAffordSlot']['rva'] == afford_slot and
              found['ui/GemForgeAffordUpgrade']['rva'] == afford_upg and
              found['stations/client.UiAvailableCount']['rva'] == avail,
              f'client {build}: price tests ({afford_slot:#x}, {afford_upg:#x}) and UiAvailableCount ({avail:#x})')
        check(raw[afford_slot - 5] == 0xE8 and rel(raw, afford_slot - 5) == avail and
              raw[afford_upg - 5] == 0xE8 and rel(raw, afford_upg - 5) == avail,
              f'client {build}: both price tests follow a call to UiAvailableCount')
        check(Resolver(img, cli_mut).run()[2]['crafting.gem_sources'], f'client {build}: slim mutation baseline resolves')
        # A changed byte in PayLines or at either price test disables crafting.gem_sources
        for off in (pay_lines + 0x21, afford_slot - 5, afford_upg - 5):
            alt = copy.copy(img)
            b = bytearray(raw)
            b[off] = 0x90
            alt.img = bytes(b)
            alt.text = alt.img[alt.text_va:alt.text_va + len(img.text)]
            _, _, af = Resolver(alt, cli_mut).run()
            check(not af['crafting.gem_sources'], f'client {build}: changed byte at {off:#x} disables crafting.gem_sources')

    print(f'gem sources sigdb: {checks} passed, 0 failed')


if __name__ == '__main__':
    main()

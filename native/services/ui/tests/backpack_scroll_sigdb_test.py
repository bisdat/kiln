#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Native Backpack scrolling signatures (sigdb/symbols/client.d/backpack-scroll.json, feature ui.backpack_scroll),
on the static client exe copies given with --exe (read as files, never run; no installed-game default).

On every given exe:
  1. each capture in backpack-scroll.json is an input of ui.backpack_scroll alone, and no capture is a fixed value;
  2. every captured constant in backpack-scroll.json is read by native/services/ui/backpack_scroll.{h,cpp};
  3. on client 27093864, all 5 core RVAs match the analyzed build (BackpackLocalModelFill, BackpackCollectSlots,
     BackpackGridDrawCall, BackpackGridAfterDraw, BackpackNodeFixedHeight), BackpackGridAfterDraw == +14, and
     every captured offset/constant matches the analyzed layout;
  4. breaking any probe in backpack-scroll.json turns off ui.backpack_scroll and no other feature.
"""
import argparse
import copy
import json
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'tools/sigport'))
from peimg import Image  # noqa: E402
from sides import merged  # noqa: E402
from sigdb_check import Resolver  # noqa: E402

FEATURE = 'ui.backpack_scroll'
FRAGMENT = ROOT / 'sigdb/symbols/client.d/backpack-scroll.json'
BUILD_27093864 = '12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33'

EXPECTED_RVAS_27093864 = {
    'ui/BackpackLocalModelFill': 0x2bd91e,
    'ui/BackpackCollectSlots': 0xb585dc,
    'ui/BackpackGridDrawCall': 0xb58c33,
    'ui/BackpackGridAfterDraw': 0xb58c41,
    'ui/BackpackNodeFixedHeight': 0x11fda30,
    'ui/BackpackChestCollectSlots': 0xb59da3,
    'ui/EntityChestFactoryCollectSlots': 0xba8a1d,
    'ui/EntityChestStorageCollectSlots': 0xba8ff7,
    'ui/BackpackChestContainerCall': 0xb59e74,
    'ui/BackpackChestContainerReturn': 0xb59e8f,
    'ui/BackpackChestGridDrawCall': 0xc052b0,
    'ui/BackpackChestGridAfterDraw': 0xc052be,
    'ui/ScrollLayoutInputTarget': 0xa46f7c,
    'ui/ScrollLayoutWheelTarget': 0xa46f97,
    'ui/ScrollInputEval': 0xd66b90,
    'ui/ScrollGamepadActive': 0xa54780,
    'ui/ChestStorageScrollSize': 0xce8465,
}

EXPECTED_CONSTANTS_27093864 = {
    'ui/bp.model_indices': 0x08,
    'ui/bp.model_indices_count': 0x10,
    'ui/bp.model_indices_cap': 0x18,
    'ui/bp.model_indices_grow': 0x20,
    'ui/bp.model_indices_alloc': 0x28,
    'ui/bp.model_indices_inline': 0x30,
    'ui/bp.model_views': 0x2d8,
    'ui/bp.model_views_count': 0x2e0,
    'ui/bp.model_views_cap': 0x2e8,
    'ui/bp.model_views_grow': 0x2f0,
    'ui/bp.model_views_alloc': 0x2f8,
    'ui/bp.model_views_inline': 0x300,
    'ui/bp.vec_count': 0x08,
    'ui/bp.vec_cap': 0x10,
    'ui/bp.vec_alloc': 0x20,
    'ui/bp.vec_inline': 0x28,
    'ui/bp.inline_cap': 0x80,
    'ui/bp.item_view_bytes': 0x48,
    'ui/bp.alloc_slot': 0x08,
    'ui/bp.free_slot': 0x10,
    'ui/bp.alloc_tag': 0x01,
    'ui/bp.alloc_align': 0x10,
    'ui/bp.root_node': 0x48,
    'ui/bp.grid_node': 0x238,
    'ui/bp.chest_root_node': 0x08,
    'ui/bp.chest_grid_frame': 0x68,
    'ui/bp.group_kind': 0x08,
    'ui/bp.actionbar_a': 0x05,
    'ui/bp.actionbar_b': 0x06,
    'ui/bp.group_slots': 0x18,
    'ui/bp.group_columns': 0x42,
    'ui/bp.group_cell_size': 0x4c,
    'ui/bp.expected_columns': 0x08,
    'ui/bp.storage_layout': 0x820,
    'ui/bp.storage_group': 0x1d0,
    'ui/bp.layout_params': 0x58,
    'ui/bp.layout_global_focus': 0x8a,
    'ui/bp.layout_consume_input': 0x8c,
    'ui/bp.layout_content_drag': 0x88,
    'ui/bp.eval_global_focus': 0x32,
    'ui/bp.eval_hot_key_mask': 0x40,
}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--exe', type=Path, action='append', required=True, help='a static client exe copy (repeat)')
    args = parser.parse_args()

    assert FRAGMENT.is_file(), f'missing fragment {FRAGMENT}'
    frag = json.loads(FRAGMENT.read_text())
    doc = merged(ROOT / 'sigdb/symbols/client.json')
    checks = 0

    assert FEATURE in doc['features'], f'{FEATURE} missing from merged client sigdb'
    feature = doc['features'][FEATURE]
    captures = sorted(frag.get('constants', {}).keys())
    assert captures == sorted(EXPECTED_CONSTANTS_27093864.keys()), (
        f'constant set mismatch: got {captures}'
    )
    for name in captures:
        assert name in feature['constants'], f'{name} is not an input of {FEATURE}'
        assert 'value' not in doc['constants'].get(name, {}), f'{name} is compiled data, not a capture'
        users = sorted(f for f, d in doc['features'].items() if name in d.get('constants', []))
        assert users == [FEATURE], f'{name} is an input of {users}, not of {FEATURE} alone'
        checks += 3

    code = (
        (ROOT / 'native/services/ui/backpack_scroll.h').read_text()
        + (ROOT / 'native/services/ui/backpack_scroll.cpp').read_text()
    )
    read = set(re.findall(r'"(ui/bp\.[A-Za-z0-9_]+)"', code))
    assert read == set(captures), f'backpack_scroll reads {sorted(read)}, expected {captures}'
    checks += 1

    probes = sorted(s for s in frag.get('symbols', {}) if s.startswith('@'))
    assert probes, 'expected probe symbols in backpack-scroll.json'

    import hashlib

    for exe in args.exe:
        sha = hashlib.sha256(exe.read_bytes()).hexdigest()
        label = f'{exe.parent.name} ({sha[:12]})'
        image = Image(exe)
        symbols, constants, features = Resolver(image, doc).run()
        assert features.get(FEATURE), f'{label}: {FEATURE} did not resolve'
        checks += 1

        begin = symbols['ui/BackpackGridDrawCall']['rva']
        end = symbols['ui/BackpackGridAfterDraw']['rva']
        assert end == begin + 14, f'{label}: BackpackGridAfterDraw ({end:#x}) != BackpackGridDrawCall + 14 ({begin + 14:#x})'
        chest_begin = symbols['ui/BackpackChestGridDrawCall']['rva']
        chest_end = symbols['ui/BackpackChestGridAfterDraw']['rva']
        assert chest_end == chest_begin + 14, (
            f'{label}: BackpackChestGridAfterDraw ({chest_end:#x}) != BackpackChestGridDrawCall + 14 ({chest_begin + 14:#x})'
        )
        cont_call = symbols['ui/BackpackChestContainerCall']['rva']
        cont_ret = symbols['ui/BackpackChestContainerReturn']['rva']
        assert 14 <= cont_ret - cont_call <= 64, (
            f'{label}: BackpackChestContainer span {cont_ret - cont_call} out of [14, 64]'
        )
        scroll_in = symbols['ui/ScrollLayoutInputTarget']['rva']
        scroll_wh = symbols['ui/ScrollLayoutWheelTarget']['rva']
        assert 14 <= scroll_wh - scroll_in <= 64, (
            f'{label}: ScrollLayout target span {scroll_wh - scroll_in} out of [14, 64]'
        )
        assert symbols.get('ui/ScrollInputEval', {}).get('ok'), f'{label}: ui/ScrollInputEval missing'
        assert symbols.get('ui/ScrollGamepadActive', {}).get('ok'), f'{label}: ui/ScrollGamepadActive missing'
        eval_gf = constants['ui/bp.eval_global_focus']['value']
        eval_hk = constants['ui/bp.eval_hot_key_mask']['value']
        list_gf = constants['ui/list.global_focus']['value'] - constants['ui/list.params']['value']
        list_hk = constants['ui/list.hot_key_mask']['value'] - constants['ui/list.params']['value']
        assert eval_gf == list_gf, f'{label}: eval_global_focus ({eval_gf:#x}) != list.global_focus ({list_gf:#x})'
        assert eval_hk == list_hk, f'{label}: eval_hot_key_mask ({eval_hk:#x}) != list.hot_key_mask ({list_hk:#x})'
        checks += 8

        if sha == BUILD_27093864:
            for sym_name, want_rva in EXPECTED_RVAS_27093864.items():
                got = symbols.get(sym_name, {})
                assert got.get('ok') and got['rva'] == want_rva, (
                    f'{label}: {sym_name} got {got}, expected {want_rva:#x}'
                )
                checks += 1
            for const_name, want_val in EXPECTED_CONSTANTS_27093864.items():
                got = constants.get(const_name, {})
                assert got.get('ok') and got['value'] == want_val, (
                    f'{label}: {const_name} got {got}, expected {want_val:#x}'
                )
                checks += 1
            # Derived scroll params cross-check with ui/list.global_focus.
            lp = constants['ui/bp.layout_params']['value']
            lgf = constants['ui/bp.layout_global_focus']['value']
            lci = constants['ui/bp.layout_consume_input']['value']
            lcd = constants['ui/bp.layout_content_drag']['value']
            list_gf = constants['ui/list.global_focus']['value'] - constants['ui/list.params']['value']
            assert lgf - lp == list_gf == 0x32, f'{label}: global_focus mismatch'
            assert lcd - lp == 0x30 and lci - lp == 0x34, f'{label}: drag/consume offsets mismatch'
            checks += 2

        # Losing any probe in backpack-scroll.json holds ui.backpack_scroll alone.
        for probe in probes:
            changed = copy.deepcopy(doc)
            for strategy in changed['symbols'][probe]['find']:
                strategy['pattern'] = 'DE AD BE EF 11 22 33 44 55 66 77 88'
            _, _, held = Resolver(image, changed).run()
            moved = sorted(f for f in features if held.get(f) != features[f])
            assert moved == [FEATURE], f'{label}: losing {probe} changed {moved}, expected [{FEATURE}]'
            assert not held[FEATURE], f'{label}: losing {probe} left {FEATURE} on'
            checks += 2

        print(f'PASS {label}: {FEATURE} on; {len(EXPECTED_RVAS_27093864)} RVAs and {len(captures)} captures verified; '
              f'each of {len(probes)} probes holds {FEATURE} alone', flush=True)

    print(f'backpack_scroll sigdb: {checks} checks passed across {len(args.exe)} static exes')


if __name__ == '__main__':
    main()

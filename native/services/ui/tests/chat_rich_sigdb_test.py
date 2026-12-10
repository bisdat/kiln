#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline checks of the rich chat lines' sigdb definitions (sigdb/symbols/client.d/chatui-rich.json); no game process.

1. Every sigdb name chat_rich.cpp reads is gated by chat.ui.rich, chat.ui.images or chat.ui.linecolor, and every name a
   feature lists is declared.
2. With client exes (KILN_CLIENT_EXES=a:b:c or KILN_CLIENT_EXE; read as files, never run): the three features resolve with the merged client definitions; on the builds measured (26430625 5d9ef2f1,
   27054636 9dc2f50d, 27063612 20f1d447, 27093864 12360f80) the captures have the values the static proofs read; a broken capture turns off
   only its own feature (images or line colours without rich lines going, rich lines without its layout).
"""
import copy
import hashlib
import json
import os
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(root / 'tools/sigport'))
from peimg import Image  # noqa: E402
from sigdb_check import Resolver  # noqa: E402
from sides import merged  # noqa: E402

frag = json.loads((root / 'sigdb/symbols/client.d/chatui-rich.json').read_text())
F = frag['features']
for name in ('chat.ui.rich', 'chat.ui.images', 'chat.ui.linecolor'):
    assert name in F, 'feature missing: ' + name
doc = merged(str(root / 'sigdb/symbols/client.json'))
for name in [n for n, d in doc.get('symbols', {}).items() if isinstance(d, dict) and 'sig' in d and 'find' not in d]:
    doc.setdefault('sigs', {})[name] = doc['symbols'].pop(name)['sig']
declared = set(doc['symbols']) | set(doc['constants'])
captured = set()
for d in doc['symbols'].values():
    for f in d.get('find', []) if isinstance(d, dict) else []:
        captured |= set(re.findall(r'\{([^}:]+):rel32\}', f.get('pattern', '')))
for fname, feat in F.items():
    for n in feat['symbols'] + feat['constants']:
        assert n in declared or n in captured, f'{fname} lists {n}, which sigdb does not declare or capture'

gated = set()
for fname in ('chat.ui.rich', 'chat.ui.images', 'chat.ui.linecolor'):
    gated |= set(F[fname]['symbols']) | set(F[fname]['constants'])
source = root / 'native/services/ui/chat_rich.cpp'
code = source.read_text() if source.is_file() else ''
used = set(re.findall(r'"((?:chatui|ui)/[A-Za-z0-9_.]+)"', code))
if code:  # the renderer (S2.4)
    assert used, 'chat_rich.cpp names no sigdb symbol'
    assert used <= gated, f'read but not gated by a rich chat feature: {sorted(used - gated)}'
    # The entries of NativeTextLine and LineEscape are never hooked: only the two return points inside LineRender.
    hooked = set(re.findall(r'gf::chat::[A-Za-z0-9_:]+::observe\([^;]*?"([A-Za-z]+/[A-Za-z0-9_.]+)"\)', code, re.S))
    assert hooked == {'chatui/LineTextEscapeReturn', 'chatui/LineTextReturn'}, hooked
    assert 'chatui/LineEscape"' not in code and 'ui/NativeTextLine"' not in code

exes = [p for p in os.environ.get('KILN_CLIENT_EXES', '').split(':') if p] or \
    ([os.environ['KILN_CLIENT_EXE']] if os.environ.get('KILN_CLIENT_EXE') else [])
if not exes:
    print('chat_rich_sigdb: names gated; no client exe given (KILN_CLIENT_EXES), resolve checks skipped')
    sys.exit(0)

WANT = {  # the values the static proofs read on every measured build (out/chat-rich-native/static-proofs.txt)
    'chatui/line.tag1': 0x160, 'chatui/line.tag2': 0x164, 'chatui/lr.text_result': 0xb0,
    'chatui/lr.text_result_text': 0xb8, 'chatui/lr.textobj': 0x1c0, 'chatui/textobj.color_flag': 0x40,
    'chatui/textobj.color_bit': 1, 'chatui/markup.tag_stride': 0x20, 'chatui/markup.tag_count': 16,
    'chatui/markup.tag_path': 0x10, 'chatui/markup.image_stride': 0x20, 'chatui/markup.image_count': 22,
}
MEASURED = ('5d9ef2f1', '9dc2f50d', '20f1d447', '12360f80')


def broken(d, symbol, old, new):
    d = copy.deepcopy(d)
    f = d['symbols'][symbol]['find'][0]
    assert old in f['pattern'], (symbol, old)
    f['pattern'] = f['pattern'].replace(old, new, 1)
    return d


for exe in exes:
    path = Path(exe)
    assert path.is_file(), exe
    image = Image(path)
    sha = hashlib.sha256(path.read_bytes()).hexdigest()

    def resolve(d):
        return Resolver(image, copy.deepcopy(d)).run()

    syms, consts, feats = resolve(doc)
    for fname in ('chat.ui.rich', 'chat.ui.images', 'chat.ui.linecolor'):
        assert feats[fname], f'{fname} does not resolve on {sha[:8]}'
    if sha[:8] in MEASURED:
        for name, value in WANT.items():
            assert consts[name]['ok'] and consts[name]['value'] == value, f'{sha[:8]} {name}: {consts[name]}'
    # the two hook sites are return points of calls inside LineRender
    lr = syms['chatui/LineRender']['rva']
    for site in ('chatui/LineTextEscapeReturn', 'chatui/LineTextReturn'):
        at = syms[site]['rva']
        assert lr < at < lr + 4096 and image.img[at - 5] == 0xE8, f'{site} is not a call return in LineRender'
    # a missing piece turns off only its own feature
    f = resolve(broken(doc, '@chatui/TextColorBits', '66 83 CA', '66 83 CB'))[2]
    assert f['chat.ui.rich'] and not f['chat.ui.linecolor'], 'colour bits: only line colours go'
    f = resolve(broken(doc, 'chatui/MarkupImageLookup', '49 8B FF 33 DB', '49 8B FE 33 DB'))[2]
    assert f['chat.ui.rich'] and not f['chat.ui.images'], 'image table: only images go'
    f = resolve(broken(doc, '@chatui/LineRender.escape', '40 38 7D', '40 38 7E'))[2]
    assert not f['chat.ui.rich'] and f['chat.ui.linecolor'], 'escape result layout: rich lines go'
    f = resolve(broken(doc, 'chatui/MarkupTagLookup', '33 DB 4D 8B F7', '33 DB 4D 8B F6'))[2]
    assert not f['chat.ui.rich'], 'tag table: rich lines go'
    print(f'chat_rich_sigdb: {sha[:8]}: rich, images and line colours resolve; broken captures switch off their own feature')
print(f'chat_rich_sigdb: all checks passed ({len(exes)} exe(s))')

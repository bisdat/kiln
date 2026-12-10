#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline checks of the chat colours' sigdb definitions (sigdb/symbols/client.d/chatui-colors.json); no game process.

1. Every sigdb name chat_colors.cpp reads is gated by chat.ui.colors or chat.ui.namecolor, every name a feature lists is
   declared or captured, and the hooks are exactly the three sites (two markup misses, the name style's call return).
2. With client exes (KILN_CLIENT_EXES=a:b:c or KILN_CLIENT_EXE; read as files, never run; never the Steam folder): both
   features resolve with the merged client definitions; on the builds measured (26430625 5d9ef2f1, 27054636 9dc2f50d,
   27063612 20f1d447, 27093864 12360f80) the captures have the values the static proofs read (out/chat-colors/static-proofs.txt); each
   hook site is what the hook expects (the miss's empty view load before the open site, the close search's jne landing on
   the found branch, a call return inside LineRender whose alias strings are two of the markup's aliases); a broken
   piece turns off only its own feature (and never chat.ui.rich).
"""
import copy
import hashlib
import json
import os
import re
import struct
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(root / 'tools/sigport'))
from peimg import Image  # noqa: E402
from sigdb_check import Resolver  # noqa: E402
from sides import merged  # noqa: E402

frag = json.loads((root / 'sigdb/symbols/client.d/chatui-colors.json').read_text())
F = frag['features']
for name in ('chat.ui.colors', 'chat.ui.namecolor'):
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
for fname in ('chat.ui.colors', 'chat.ui.namecolor'):
    gated |= set(F[fname]['symbols']) | set(F[fname]['constants'])
code = (root / 'native/services/ui/chat_colors.cpp').read_text()
used = set(re.findall(r'"((?:chatui|ui)/[A-Za-z0-9_.]+)"', code))
assert used, 'chat_colors.cpp names no sigdb symbol'
assert used <= gated, f'read but not gated by a chat colour feature: {sorted(used - gated)}'
hooked = set(re.findall(r'gf::chat::[A-Za-z0-9_:]+::(?:modify|observe)\([^;]*?"([A-Za-z]+/[A-Za-z0-9_.]+)"\)', code, re.S))
assert hooked == {'chatui/MarkupTagMiss', 'chatui/MarkupCloseMiss', 'chatui/NameStyleReturn'}, hooked
assert set(re.findall(r'feat\("([a-z.]+)"\)', code)) == {'chat.ui.colors', 'chat.ui.namecolor'}

exes = [p for p in os.environ.get('KILN_CLIENT_EXES', '').split(':') if p] or \
    ([os.environ['KILN_CLIENT_EXE']] if os.environ.get('KILN_CLIENT_EXE') else [])
exes = [p for p in exes if '/steamapps/' not in p.replace('\\', '/').lower()]  # never the Steam folder
if not exes:
    print('chat_colors_sigdb: names gated; no client exe given (KILN_CLIENT_EXES), resolve checks skipped')
    sys.exit(0)

WANT = {  # the values the static proofs read on every measured build
    'chatui/markup.tag_name': 0xb0, 'chatui/markup.close_name': 0xe8, 'chatui/bundle.styles_count': 4,
    'chatui/style.size': 0x58, 'chatui/lr.name_style': 0x80, 'chatui/lr.name_style_len': 0x88, 'chatui/line.account': 0x178,
}
MEASURED = ('5d9ef2f1', '9dc2f50d', '20f1d447', '12360f80')


def broken(d, symbol, old, new):
    d = copy.deepcopy(d)
    f = d['symbols'][symbol]['find'][0]
    assert old in f['pattern'], (symbol, old)
    f['pattern'] = f['pattern'].replace(old, new, 1)
    return d


def cstr(image, rva):
    b = bytes(image.img[rva:rva + 64])
    return b.split(b'\0')[0]


for exe in exes:
    path = Path(exe)
    assert path.is_file(), exe
    image = Image(path)
    sha = hashlib.sha256(path.read_bytes()).hexdigest()

    def resolve(d):
        return Resolver(image, copy.deepcopy(d)).run()

    syms, consts, feats = resolve(doc)
    for fname in ('chat.ui.rich', 'chat.ui.colors', 'chat.ui.namecolor'):
        assert feats[fname], f'{fname} does not resolve on {sha[:8]}'
    if sha[:8] in MEASURED:
        for name, value in WANT.items():
            assert consts[name]['ok'] and consts[name]['value'] == value, f'{sha[:8]} {name}: {consts[name]}'
    S = lambda n: syms[n]['rva']  # noqa: E731
    img = image.img
    # the open miss: right after `lea rax, [rip+x]` (48 8D 05) of an empty string, at `mov [rbp+d8], rbx`
    at = S('chatui/MarkupTagMiss')
    assert bytes(img[at - 7:at - 4]) == b'\x48\x8d\x05' and bytes(img[at:at + 3]) == b'\x48\x89\x5d', 'open miss site'
    empty = at + struct.unpack_from('<i', img, at - 4)[0]
    assert img[empty] == 0, 'the miss view is not empty'
    # the close miss: the search loop's jne (75 rel8, 0x13 before the site in the pattern) lands on the found branch
    at = S('chatui/MarkupCloseMiss')
    assert img[at - 0x13] == 0x75 and at - 0x11 + struct.unpack_from('<b', img, at - 0x12)[0] == S('chatui/MarkupCloseFound'), \
        'the close search does not branch to MarkupCloseFound'
    # the name site: a call return inside LineRender; the two aliases are markup aliases; the format closes with the alias
    lr, at = S('chatui/LineRender'), S('chatui/NameStyleReturn')
    assert lr < at < lr + 1024 and img[at - 5] == 0xE8, 'NameStyleReturn is not a call return in LineRender'
    tags = S('chatui/MarkupTags')
    names = set()
    for k in range(consts['chatui/markup.tag_count']['value']):
        p = struct.unpack_from('<Q', img, tags + k * consts['chatui/markup.tag_stride']['value'])[0] - image.base
        names.add(cstr(image, p))
    assert cstr(image, S('chatui/NameStyleSelf')) in names and cstr(image, S('chatui/NameStyleOther')) in names
    fmt = cstr(image, S('chatui/NameLineFormat'))
    assert fmt.count(b'%s') == 4 and fmt.startswith(b'<%s>') and b'</%s>' in fmt, fmt
    # a missing piece turns off only its own feature
    f = resolve(broken(doc, 'chatui/NameStyleReturn', '48 0F 44 C2', '48 0F 45 C2'))[2]
    assert f['chat.ui.rich'] and f['chat.ui.colors'] and not f['chat.ui.namecolor'], 'name site: only name colours go'
    f = resolve(broken(doc, 'chatui/MarkupCloseMiss', '38 86', '38 87'))[2]
    assert f['chat.ui.rich'] and not f['chat.ui.colors'] and f['chat.ui.namecolor'], 'close miss: only extra colours go'
    f = resolve(broken(doc, '@chatui/RegisterStyles.loop', '48 FF C5', '48 FF C6'))[2]
    assert f['chat.ui.rich'] and not f['chat.ui.colors'] and f['chat.ui.namecolor'], 'style list: only extra colours go'
    f = resolve(broken(doc, 'chatui/UiStylesRegister', '48 63 01', '48 63 02'))[2]
    assert f['chat.ui.rich'] and not f['chat.ui.colors'], 'bundle style list: only extra colours go'
    print(f'chat_colors_sigdb: {sha[:8]}: extra colours and name colours resolve; broken pieces switch off their own feature')
print(f'chat_colors_sigdb: all checks passed ({len(exes)} exe(s))')

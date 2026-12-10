#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline checks of the sigdb definitions clickable chat lines and the chat log read (sigdb/symbols/client.d/
chatui-rich.json, features chat.ui.click, chat.ui.log, chat.ui.lognames; GitHub #44 phases 3 and 4); no game process.

1. Every sigdb name chat_click.cpp reads is gated by chat.ui.click or chat.ui.lognames, every name chat_log.cpp reads by
   chat.ui.log; chat_click.cpp's only mid hook is at chatui/LineTextReturn, chat_log.cpp's only link on chat/ChatLogAdd.
   Every name a feature lists is declared or captured.
2. With client exes (KILN_CLIENT_EXES=a:b:c or KILN_CLIENT_EXE; read as files, never run; never the Steam folder): the
   three features resolve; on the builds measured (26430625 5d9ef2f1, 27054636 9dc2f50d, 27063612 20f1d447, 27093864 12360f80) the captures
   have the values the static proofs read (out/chat-click-native/static-proofs.txt); LineRender's prologue puts its frame
   pointer lr.entry below its return address; LineRender has exactly two callers, the HUD chat's and the Social tab's
   (so its return address tells them apart); ClientReceiveAddLine returns from a call of ChatLogAdd; and a broken
   capture turns off only its own feature.
"""
import copy
import hashlib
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

doc = merged(str(root / 'sigdb/symbols/client.json'))
for name in [n for n, d in doc.get('symbols', {}).items() if isinstance(d, dict) and 'sig' in d and 'find' not in d]:
    doc.setdefault('sigs', {})[name] = doc['symbols'].pop(name)['sig']
F = doc['features']
for name in ('chat.ui.click', 'chat.ui.log', 'chat.ui.lognames'):
    assert name in F, 'feature missing: ' + name
declared = set(doc['symbols']) | set(doc['constants'])
captured = set()
for d in doc['symbols'].values():
    for f in d.get('find', []) if isinstance(d, dict) else []:
        captured |= set(re.findall(r'\{([^}:]+):rel32\}', f.get('pattern', '')))
for fname in ('chat.ui.click', 'chat.ui.log', 'chat.ui.lognames'):
    for n in F[fname]['symbols'] + F[fname]['constants']:
        assert n in declared or n in captured, f'{fname} lists {n}, which sigdb does not declare or capture'


def gated(*features):
    out = set()
    for f in features:
        out |= set(F[f]['symbols']) | set(F[f]['constants'])
    return out


def names(path):
    code = (root / path).read_text()
    return code, set(re.findall(r'"((?:chatui|chat|ui)/[A-Za-z0-9_.]+)"', code))


click_code, click_used = names('native/services/ui/chat_click.cpp')
assert click_used, 'chat_click.cpp names no sigdb symbol'
assert click_used <= gated('chat.ui.click', 'chat.ui.lognames'), \
    f'chat_click.cpp reads names its features do not gate: {sorted(click_used - gated("chat.ui.click", "chat.ui.lognames"))}'
hooks = re.findall(r'gf::([A-Za-z0-9_:]+)::(?:observe|modify|before|after|override_fn)\(', click_code)
assert hooks == ['chat::lineRender::tap_textReturn'] and 'KILN_GF_SUB_CHECKED' in click_code, 'chat_click.cpp hooks LineTextReturn only'
assert '"chat/ChatLogAdd"' not in click_code and 'chatLogAdd' not in click_code, 'chat_click.cpp never hooks ChatLogAdd (chat_log.cpp does)'
log_code, log_used = names('native/services/ui/chat_log.cpp')
assert log_used <= gated('chat.ui.log'), f'chat_log.cpp reads names chat.ui.log does not gate: {sorted(log_used - gated("chat.ui.log"))}'
log_hooks = re.findall(r'gf::([A-Za-z0-9_:]+)::(?:observe|modify|before|after|override_fn)\(', log_code)
assert log_hooks == ['chat::chatLogAdd'] and 'kiln.ui/chat log (ChatLogAdd)' in log_code and 'MidHook' not in log_code and 'RawHook' not in log_code
# the chat log never writes a file or logs a line's text: no file API, every logf a fixed text
for banned in ('ofstream', 'CreateFile', 'fopen', 'WriteFile'):
    assert banned not in log_code, f'chat_log.cpp must stay in memory ({banned})'
for call in re.findall(r'logf\([^;]*;', log_code + click_code, re.S):
    assert 'text' not in re.sub(r'"[^"]*"', '', call), f'a kiln.log line with chat text? {call[:80]}'

exes = [p for p in os.environ.get('KILN_CLIENT_EXES', '').split(':') if p] or \
    ([os.environ['KILN_CLIENT_EXE']] if os.environ.get('KILN_CLIENT_EXE') else [])
exes = [e for e in exes if '.local/share/Steam' not in e]
if not exes:
    print('chat_click_sigdb: names gated; no client exe given (KILN_CLIENT_EXES), resolve checks skipped')
    sys.exit(0)

WANT = {  # what the static proofs read on every measured build (out/chat-click-native/static-proofs.txt)
    'chatui/lr.entry': -0x378, 'chatui/lr.text_arg': 0x60, 'chatui/line.own': 0, 'chatui/lr.textobj_node': 0x1c8,
    'chatui/line.name': 0x10, 'chatui/line.text': 0x148, 'chatui/line.type': 0x180, 'chatui/line.account': 0x178,
    'chatui/line.tag1': 0x160, 'chatui/line.tag2': 0x164,
}
MEASURED = ('5d9ef2f1', '9dc2f50d', '20f1d447', '12360f80')


def broken(d, symbol, old, new):
    d = copy.deepcopy(d)
    f = d['symbols'][symbol]['find'][0]
    assert old in f['pattern'], (symbol, old)
    f['pattern'] = f['pattern'].replace(old, new, 1)
    return d


def calls_to(image, target):
    """Direct calls (E8) and jumps (E9) to `target` in the image's .text (an over-approximation: any matching bytes)."""
    data, va = image.text, image.text_va
    out = []
    for op in (b'\xe8', b'\xe9'):
        at = data.find(op)
        while 0 <= at <= len(data) - 5:
            if va + at + 5 + struct.unpack_from('<i', data, at + 1)[0] == target:
                out.append((va + at, op[0]))
            at = data.find(op, at + 1)
    return out


for exe in exes:
    path = Path(exe)
    assert path.is_file(), exe
    image = Image(path)
    sha = hashlib.sha256(path.read_bytes()).hexdigest()

    def resolve(d):
        return Resolver(image, copy.deepcopy(d)).run()

    syms, consts, feats = resolve(doc)
    for fname in ('chat.ui.click', 'chat.ui.log', 'chat.ui.lognames'):
        assert feats[fname], f'{fname} does not resolve on {sha[:8]}'
    if sha[:8] in MEASURED:
        for name, value in WANT.items():
            v = consts[name]['value']
            v = v - (1 << 32) if name == 'chatui/lr.entry' and v >= 1 << 31 else v
            assert consts[name]['ok'] and v == value, f'{sha[:8]} {name}: {consts[name]}'
    lr = syms['chatui/LineRender']['rva']
    img = image.img
    # mov rax, rsp first: rax is the return address's slot; lea rbp, [rax + entry] then puts it at rbp - entry
    assert bytes(img[lr:lr + 3]) == bytes.fromhex('488BC4'), 'LineRender starts with mov rax, rsp'
    entry = consts['chatui/lr.entry']['value']
    entry = entry - (1 << 32) if entry >= 1 << 31 else entry
    assert -0x10000 < entry < 0 and struct.unpack_from('<i', bytes(img[lr + 17:lr + 21]))[0] == entry
    # exactly two callers: the HUD chat's loop and the Social tab's (direct calls; no tail jump)
    callers = calls_to(image, lr)
    rets = sorted(at + 5 for at, op in callers if op == 0xE8)
    assert all(op == 0xE8 for _, op in callers), f'{sha[:8]}: a jump to LineRender'
    assert rets == sorted([syms['chatui/HudLineReturn']['rva'], syms['chatui/SocialLineReturn']['rva']]), \
        f'{sha[:8]}: LineRender callers {[hex(r) for r in rets]}'
    # ClientReceiveAddLine is the return point of a call of ChatLogAdd
    ra = syms['chatui/ClientReceiveAddLine']['rva']
    add = syms['chat/ChatLogAdd']['rva']
    assert img[ra - 5] == 0xE8 and ra + struct.unpack_from('<i', bytes(img[ra - 4:ra]))[0] == add
    # LineTextReturn: the drawn text was put at rsp + text_arg for this very call (pattern), and the hook site returns there
    site = syms['chatui/LineTextReturn']['rva']
    assert lr < site < lr + 4096 and img[site - 5] == 0xE8
    # a missing piece turns off only its own feature
    f = resolve(broken(doc, '@chatui/LineRender.entry', '48 8D A8', '48 8D A9'))[2]
    assert not f['chat.ui.click'] and f['chat.ui.rich'] and f['chat.ui.log'] and f['chat.ui.lognames'], 'entry: clicks go'
    f = resolve(broken(doc, '@chatui/LineRender.textarg', 'F3 45 0F 5C C2', 'F3 45 0F 5C C3'))[2]
    assert not f['chat.ui.lognames'] and f['chat.ui.click'] and f['chat.ui.log'], 'drawn text: the log keeps its lines'
    f = resolve(broken(doc, '@chatui/LineRender.own', '84 C9', '84 CA'))[2]
    assert not f['chat.ui.lognames'] and f['chat.ui.click'], 'own byte: names go'
    f = resolve(broken(doc, 'chatui/ClientReceiveAddLine', 'C6 85', 'C6 86'))[2]
    assert not f['chat.ui.log'] and f['chat.ui.click'] and f['chat.ui.rich'], 'the handler call: only the log goes'
    print(f'chat_click_sigdb: {sha[:8]}: clicks, the log and its names resolve; LineRender has the two chats as callers; '
          'broken captures switch off their own feature')
print(f'chat_click_sigdb: all checks passed ({len(exes)} exe(s))')

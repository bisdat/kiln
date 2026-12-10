#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline checks of the controller's keyboard request in the game's chat (lane chat-pad, #44 phase 5; sigdb feature
chat.ui.padkeyboard in sigdb/symbols/client.d/chatui.json); no game process.

1. chat_input_probe.cpp reads chatui/TextInputFocus only after feature chat.ui.padkeyboard, and calls it from the scoped
   TextInputProcess hook only (pad_keyboard: the editing field takes one request per press). The feature lists what that call relies on.
2. With client exes (KILN_CLIENT_EXES=a:b:c or KILN_CLIENT_EXE; read as files, never run; never the Steam folder): the
   feature resolves; TextInputFocus calls TextInputState (its rel32, so no hash or offset is compiled in) and has
   exactly three direct callers on every measured build, one of them the Social tab's chat right after its
   TextInputProcess call (the game's own keyboard request there) and none in the HUD chat (why Kiln adds Y); a broken
   pattern turns off only chat.ui.padkeyboard, never history or completion.
"""
import copy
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
F = doc['features']
pad = F['chat.ui.padkeyboard']
assert 'chatui/TextInputFocus' in pad['symbols'] and 'chatui/TextInputState' in pad['symbols']
for name in ('chatui/TextInputProcess', 'chatui/HudInputReturn', 'chatui/SocialInputReturn'):
    assert name in pad['symbols'], f'chat.ui.padkeyboard must list {name}: the call is made in that scoped hook'
pattern = doc['symbols']['chatui/TextInputFocus']['find'][0]['pattern']
assert '{chatui/TextInputState:rel32}' in pattern and not re.search(r'\{chatui/[^}]+:d(8|16|32)\}', pattern), \
    'TextInputFocus checks TextInputState and captures no layout value (no new compiled-in or voted game value)'

code = (root / 'native/services/ui/chat_input_probe.cpp').read_text()
assert code.count('textInputFocus::is_resolved') == 1
assert code.count('textInputFocus::call') == 1
install = code[code.index('static void install_pad('):]
install = install[:install.index('\n}\n')]
assert '"chat.ui.padkeyboard"' in install and 'gf::chat::textInputFocus::is_resolved(gf_api)' in install, \
    'TextInputFocus is resolved only together with its feature'
assert code.count('game_focus(') == 2, 'one definition, one call'
assert 'if (!game_focus(widget, label))' in code[code.index('void pad_keyboard('):]
hook = code[code.index('void on_input_before('):]
hook = hook[:hook.index('\n}\n')]
assert 'if (scoped && g_pad_keyboard_on.load(std::memory_order_relaxed)) pad_keyboard(ev.widget, ev.label, hud);' in hook
assert 'textInputProcess::before(gf_api, g_owner, &on_input_before' in code, 'asked before the game processes the field'
body = code[code.index('void pad_keyboard('):]
assert body.index('g_keys.take_keyboard()') < body.index('game_focus('), 'one request per accepted press, focused field only'
assert body.index('editing(game_state(widget))') < body.index('g_keys.take_keyboard()'), 'the focused field takes it'
input_cpp = (root / 'native/services/ui/input.cpp').read_text()
assert 'captured ? nullptr : g_chat_pad.load(' in input_cpp and \
    'keys_dispatch_to(k, KILN_UI_KEYS_PAD, controller, chat)' in input_cpp, \
    'the chat gets pad buttons only without capture, after the owner offer in keys_dispatch_to'
keys_cpp = (root / 'native/services/ui/keys.cpp').read_text()
assert keys_cpp.index('own_offer(e)') < keys_cpp.index('chat(key.vk, key.mods, key.down != 0)') < \
    keys_cpp.index('subs = g_subs'), 'owners, then chat, then ordinary key subscribers'
assert 'io->suggestions = g_pad_on.load(std::memory_order_acquire) ? 1u : 0u;' in code, \
    'the private hint capability must follow the native pad kill switch'

exes = [p for p in os.environ.get('KILN_CLIENT_EXES', '').split(':') if p] or \
    ([os.environ['KILN_CLIENT_EXE']] if os.environ.get('KILN_CLIENT_EXE') else [])
exes = [e for e in exes if '.local/share/Steam' not in e]
if not exes:
    print('chat_pad_sigdb: names gated; no client exe given (KILN_CLIENT_EXES), resolve checks skipped')
    sys.exit(0)


def direct_calls(image, target):
    data, va = image.text, image.text_va
    out, at = [], data.find(b'\xe8')
    while 0 <= at <= len(data) - 5:
        if va + at + 5 + struct.unpack_from('<i', data, at + 1)[0] == target:
            out.append(va + at)
        at = data.find(b'\xe8', at + 1)
    return out


for exe in exes:
    path = Path(exe)
    assert path.is_file(), exe
    image = Image(path)
    syms, consts, feats = Resolver(image, copy.deepcopy(doc)).run()
    for f in ('chat.ui.input', 'chat.ui.completion', 'chat.ui.padkeyboard'):
        assert feats[f], f'{f} does not resolve on {exe}'
    focus = syms['chatui/TextInputFocus']['rva']
    state = syms['chatui/TextInputState']['rva']
    # The game's opener and our scoped focus check must refer to the same widget state, not just the same lookup fn.
    state_hash = (consts['chatui/state.hash.hi']['value'] << 32) | consts['chatui/state.hash.lo']['value']
    assert struct.unpack_from('<Q', image.img, focus + 0x1c)[0] == state_hash, \
        f'{exe}: TextInputFocus uses a different text-field state key'
    call = bytes(image.img[focus + 0x2d:focus + 0x32])
    assert call[0] == 0xE8 and focus + 0x32 + struct.unpack_from('<i', call, 1)[0] == state
    callers = direct_calls(image, focus)
    assert len(callers) == 3, f'{exe}: TextInputFocus callers {[hex(c) for c in callers]}'
    social = syms['chatui/SocialInputReturn']['rva']
    hud_ret = syms['chatui/HudInputReturn']['rva']
    assert sum(1 for c in callers if social < c < social + 0x200) == 1, f'{exe}: no Social chat keyboard request'
    hud = syms['chatui/HudChatWindow']['rva']
    assert not any(hud <= c <= hud_ret + 0x400 for c in callers), f'{exe}: the HUD chat asks for the keyboard itself now'
    broken = copy.deepcopy(doc)
    broken['symbols']['chatui/TextInputFocus']['find'][0]['pattern'] = pattern.replace('0F B6 FA', '0F B6 FB', 1)
    bf = Resolver(image, broken).run()[2]
    assert not bf['chat.ui.padkeyboard'] and bf['chat.ui.input'] and bf['chat.ui.completion'], \
        'a TextInputFocus that no longer matches turns off only the pad keyboard'
    print(f'chat_pad_sigdb: {path.parent.name}: TextInputFocus {focus:#x}, callers {[hex(c) for c in callers]}')
print('chat_pad_sigdb: ok')

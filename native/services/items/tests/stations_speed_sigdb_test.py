#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""0.2.0-dev.32.37 (a station cycle's time, Stations.SetTimeLeft): qualify stations.time_left (sigdb server.d/stations.json, shared by the client)
on static copies of the game's executables: the files are read, never run. Give any number of --exe; each must be a build
this test knows (its sha256), every one given is checked.

What it pins (docs/re/stations.md section 17): factory_station's Running branch ends a cycle when the program clock reaches
TimeAdd(recipeStart, duration x speed), with no pause term; its pause stores recipePauseDuration = now - recipeStart and its
resume sets recipeStart = now - recipePauseDuration, both reading the program clock (gameplay/ProgramTime). Kiln's per-base
speed rests on exactly that: recipeStart (Running) or recipePauseDuration (Paused) alone holds a cycle's time left. A changed
byte in the pause's store turns the feature off."""
import argparse
import copy
import hashlib
from pathlib import Path
import struct
import sys
sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'tools/sigport'))
from peimg import Image
from sides import compose
from sigdb_check import Resolver

checks = 0
# sha256 -> (side, build, factory_station, pause, resume)
KNOWN = {
    'f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2': ('server', 26430253, 0xf5980, 0xe8a60, 0x110e20),
    'c5c9fe50c6398d2adedd98923c2d04bf9d9b4af64c1447ac167cdf8f874ff84f': ('server', 26404334, 0xf5980, 0xe8a60, 0x110e20),
    'd6037fd60049a7f4a596f8d5015441e27ffa8d607893ed57231d8cb1c08a3605': ('server', 27054986, 0xf78b0, 0xea8b0, 0x112ce0),
    '3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956': ('server', 27094742, 0xf78b0, 0xea8b0, 0x112ce0),
    '41bef0566eefafc2c40e44d40d3c95249c718958f11a4677980a063e9fa35ea3': ('server', 27235125, 0xf78a0, 0xea8a0, 0x112cd0),
    '598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6': ('client', 27234833, 0x339e60, 0x32d160, 0x355730),
    'ce6fdba63e27': ('client', 26404966, 0x335da0, 0x329180, 0x3516e0),  # prefix: matched below
}
TIME_ADD = bytes.fromhex('49B8FFFFFFFFFFFFFF7F48B80000000000000080')  # mov r8, INT64_MAX; mov rax, INT64_MIN (saturating add)


def check(ok, text):
    global checks
    checks += 1
    if not ok:
        raise AssertionError(text)
    print('PASS ' + text, flush=True)


def doc_for(side):
    parts = {name: doc for name, doc, _ in compose(side)}
    st, gp = parts['stations.json'], parts['gameplay.json']
    doc = {'symbols': copy.deepcopy(st['symbols']), 'constants': copy.deepcopy(st['constants']),
           'features': {'speed': copy.deepcopy(st['features']['stations.time_left'])}}
    for k in ('gameplay/ProgramTime',):
        if k in gp['symbols']:
            doc['symbols'][k] = copy.deepcopy(gp['symbols'][k])
    return doc, gp


def rel(raw, at):
    return at + 5 + struct.unpack_from('<i', raw, at + 1)[0]


def program_time(image, side, gp):
    """gameplay/ProgramTime as gameplay.json resolves it (its own file, every symbol it needs)."""
    doc = {'symbols': copy.deepcopy(gp['symbols']), 'constants': copy.deepcopy(gp.get('constants', {})), 'features': {}}
    found, _, _ = Resolver(image, doc).run()
    r = found.get('gameplay/ProgramTime', {})
    return r.get('rva') if r.get('ok') else None


def known(sha):
    if sha in KNOWN:
        return KNOWN[sha]
    for k, v in KNOWN.items():
        if len(k) < 64 and sha.startswith(k):
            return v
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--exe', action='append', required=True)
    args = ap.parse_args()
    for path in map(Path, args.exe):
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        want = known(sha)
        check(want is not None, f'{path.name} {sha[:12]}: a build this test knows')
        side, build, update, pause, resume = want
        tag = f'{side} {build}'
        image = Image(path)
        doc, gp = doc_for(side)
        found, consts, features = Resolver(image, doc).run()
        check(features['speed'], f'{tag}: stations.time_left resolves')
        check(found['stations/FactoryStationUpdate']['rva'] == update, f'{tag}: factory_station = {update:#x}')
        check(found['stations/FactoryPause']['rva'] == pause, f'{tag}: its pause = {pause:#x}')
        check(found['stations/FactoryResume']['rva'] == resume, f'{tag}: its resume = {resume:#x}')
        check(consts['stations/factory.recipe_start']['value'] == 0x50 and consts['stations/factory.pause_duration']['value'] == 0x58,
              f'{tag}: recipeStart +0x50, recipePauseDuration +0x58 (FactoryStation, 104 bytes)')
        raw = image.img
        clock = program_time(image, side, gp)
        check(clock is not None, f'{tag}: gameplay/ProgramTime resolves ({clock:#x})' if clock else f'{tag}: gameplay/ProgramTime resolves')
        # the Running branch: cvttsd2si rdx (duration x speed); call TimeAdd(start, rdx); ...; call ProgramTime; cmp [rax], rbx; jge
        end = bytes.fromhex('F2480F2CD0E8')
        at = raw.find(end, update, update + 896)
        check(at > 0 and raw.find(end, at + 1, update + 896) < 0, f'{tag}: one duration conversion in factory_station')
        add = rel(raw, at + 5)
        check(raw[add:add + len(TIME_ADD)] == TIME_ADD, f'{tag}: the end is the saturating TimeAdd(recipeStart, duration) ({add:#x})')
        check(raw[at - 0x28:at - 0x24] == bytes.fromhex('488B4B50'), f'{tag}: its first argument is recipeStart (mov rcx, [rbx+0x50])')
        call2 = at + 22
        check(raw[call2] == 0xE8 and rel(raw, call2) == clock, f'{tag}: then the program clock (ProgramTime)')
        check(raw[call2 + 5:call2 + 9] == bytes.fromhex('4839187D'), f'{tag}: now >= end completes (cmp [rax], rbx; jge)')
        # the pause and the resume read the program clock
        for name, fn in (('pause', pause), ('resume', resume)):
            hits = [i for i in range(fn, fn + 0x1c0) if raw[i] == 0xE8 and rel(raw, i) == clock]
            check(len(hits) == 1, f'{tag}: the {name} reads the program clock once')
        check(raw.find(bytes.fromhex('C60002'), pause, pause + 0x50) > 0, f'{tag}: the pause writes state 2 (Paused)')
        # a changed byte in the pause's store (mov [rax+0x58], rbx -> mov [rax+0x50], rbx) turns the feature off
        store = raw.find(bytes.fromhex('48895858'), pause, pause + 0x150)
        check(store > 0, f'{tag}: the pause stores recipePauseDuration')
        bad = bytearray(raw)
        bad[store + 3] = 0x50
        image.img = bytes(bad)
        _, _, off = Resolver(image, doc).run()
        check(not off['speed'], f'{tag}: a pause that stores elsewhere leaves stations.time_left off')
    print(f'{checks} checks passed')


if __name__ == '__main__':
    main()

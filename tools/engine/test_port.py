#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""tools/engine/port.py: its JSON is ShroudForge's byte for byte, its completion rules refuse what they cannot show, and
(with read-only copies) it reproduces Kiln's ported profiles from their sources.

  python3 -I tools/engine/test_port.py
  KILN_ENGINE_BINARIES=<copies> KILN_ENGINE_KFC_DIR=<folder with <side>-<build>/<stem>.kfc> \\
  KILN_ENGINE_REBASE=<tools/engine/rebase/build.sh's sfrebase> python3 -I tools/engine/test_port.py
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import port as p  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
# Kiln's own ports: (new profile, the profile it was ported from). Every other sigdb/engine file is ShroudForge's.
PORTS = [('server/27054986', 'server/26430253'), ('client/27054636', 'client/26430625'),
         ('client/27063612', 'client/27054636'), ('server/27094742', 'server/27054986'),
         ('client/27093864', 'client/27063612'), ('server/27235125', 'server/27094742'),
         ('client/27234833', 'client/27093864')]


def ins(address, mnemonic, ops, raw, disp_off=0, disp_size=0, imm_off=0, imm_size=0):
    return {'a': address, 's': len(raw), 'b': raw, 'm': mnemonic, 'o': ops, 'disp_off': disp_off, 'disp_size': disp_size,
            'imm_off': imm_off, 'imm_size': imm_size, 'rip': 'rip' in ops, 'branch': False}


class Json(unittest.TestCase):
    def test_every_profile_is_written_as_shroudforge_writes_it(self):
        for path in sorted((ROOT / 'sigdb/engine').glob('*/*.json')):
            raw = path.read_text(encoding='utf-8')
            self.assertEqual(p.dumps(json.loads(raw)), raw, path.name)

    def test_pointers(self):
        doc = {'a': {'b': [{'c': 1}]}}
        self.assertEqual(p.pointer_get(doc, '/a/b/0/c'), 1)
        p.pointer_set(doc, '/a/b/0/c', 2)
        self.assertEqual(doc, {'a': {'b': [{'c': 2}]}})


class Operands(unittest.TestCase):
    def test_displacement_immediate_and_bare_memory(self):
        # mov qword ptr [rdi + 0xe195c0], rdx
        self.assertEqual(p.operands(ins(0, 'mov', 'qword ptr [rdi + 0xe195c0], rdx', bytes.fromhex('488997c095e100'), 3, 4)),
                         {'disp': 0xe195c0})
        # mov rax, qword ptr [rdi]: a memory operand without a displacement reads + 0
        self.assertEqual(p.operands(ins(0, 'mov', 'rax, qword ptr [rdi]', bytes.fromhex('488b07'))), {'disp': 0})
        # mov dword ptr [rax], 0x2a
        self.assertEqual(p.operands(ins(0, 'mov', 'dword ptr [rax], 0x2a', bytes.fromhex('c7002a000000'), 0, 0, 2, 4)),
                         {'disp': 0, 'imm': 42})
        # cmp byte ptr [rdi + 0xe195c8], 2: both
        self.assertEqual(p.operands(ins(0, 'cmp', 'byte ptr [rdi + 0xe195c8], 2', bytes.fromhex('80bfc895e10002'), 2, 4, 6, 1)),
                         {'disp': 0xe195c8, 'imm': 2})
        # a negative displacement stays signed
        self.assertEqual(p.operands(ins(0, 'mov', 'byte ptr [rbp - 0x28], 0', bytes.fromhex('c645d800'), 2, 1, 3, 1)),
                         {'disp': -0x28, 'imm': 0})


class FakeImages:
    """counterpart() from a table: (old function, old instruction) -> (old ins, new ins, quality, new function)."""

    def __init__(self, table, how=None):
        self.table, self.how, self.m = table, how or {}, {}

    def counterpart(self, fo, rva):
        return self.table.get((fo, rva), (None, None, 0.0, None))


def store(address, disp):
    raw = bytes.fromhex('488997') + disp.to_bytes(4, 'little')
    return ins(address, 'mov', 'qword ptr [rdi + %#x], rdx' % disp, raw, 3, 4)


class Rules(unittest.TestCase):
    OLD = {'id': 'enshrouded-server-1', 'kfcFormat': 4, 'ecsReadLayout': {'executionEntityManagerOffset': 0x1000}}

    def porter(self, table):
        report = {'partialProfile': json.loads(json.dumps(self.OLD)), 'target': {'kfcFormat': 4}}
        return p.Porter(json.loads(json.dumps(self.OLD)), FakeImages(table), report)

    def consumers(self, *pairs):
        table, items = {}, []
        for k, (old, new, quality) in enumerate(pairs):
            table[(0x10, 0x100 + k)] = (store(0x100 + k, old), store(0x200 + k, new) if new is not None else None, quality, 0x20)
            items.append({'sourceProcedureRva': 0x10, 'sourceInstructionRva': 0x100 + k})
        return table, items

    def test_agreeing_consumers_give_the_new_value(self):
        table, items = self.consumers((0x1000, 0x1c00 + 0x1000, 1.0), (0x1000, 0x2c00, 0.9))
        porter = self.porter(table)
        porter.consumers('/ecsReadLayout/executionEntityManagerOffset', 0x1000, items)
        self.assertEqual(porter.new['ecsReadLayout']['executionEntityManagerOffset'], 0x2c00)
        self.assertEqual(porter.evidence[0]['rule'], 'consumers')

    def test_disagreeing_unpaired_or_reshaped_consumers_refuse(self):
        for pairs in (((0x1000, 0x2c00, 1.0), (0x1000, 0x2c08, 1.0)),  # disagree
                      ((0x1000, None, 0.0),),                            # no counterpart instruction
                      ((0x1000, 0x2c00, 0.6),)):                         # not the same shape
            table, items = self.consumers(*pairs)
            with self.assertRaises(p.PortError):
                self.porter(table).consumers('/ecsReadLayout/executionEntityManagerOffset', 0x1000, items)
        with self.assertRaises(p.PortError):  # a consumer that does not hold the old value
            table, items = self.consumers((0x1008, 0x2c00, 1.0))
            self.porter(table).consumers('/ecsReadLayout/executionEntityManagerOffset', 0x1000, items)

    def test_an_unresolved_field_without_a_rule_refuses(self):
        with self.assertRaises(p.PortError) as caught:
            self.porter({}).run([{'path': '/ecsReadLayout/executionEntityManagerOffset', 'reason': 'x'}])
        self.assertIn('no rule completes it', str(caught.exception))

    def test_a_rule_never_overrides_what_the_rebase_proved(self):
        table, items = self.consumers((0x1000, 0x2c00, 1.0))
        porter = self.porter(table)
        porter.proved['/ecsReadLayout/executionEntityManagerOffset'] = 0x1000
        with self.assertRaises(p.PortError) as caught:
            porter.consumers('/ecsReadLayout/executionEntityManagerOffset', 0x1000, items)
        self.assertIn('the rebase proved', str(caught.exception))

    def test_a_procedure_needs_the_matcher_to_agree(self):
        porter = self.porter({})
        porter.old['systemDependencyLayout'] = {'recordBuilderRva': 0x100}
        porter.new['systemDependencyLayout'] = {'recordBuilderRva': 0x100}
        porter.img.m, porter.img.how = {0x100: 0x180}, {0x100: ('identical', 1.0)}
        porter.procedure('/systemDependencyLayout/recordBuilderRva', {'sourceRva': 0x100, 'targetRva': 0x180})
        self.assertEqual(porter.new['systemDependencyLayout']['recordBuilderRva'], 0x180)
        for m, how in (({0x100: 0x190}, ('identical', 1.0)), ({0x100: 0x180}, ('anchor', 0.7))):
            porter.img.m, porter.img.how = m, {0x100: how}
            with self.assertRaises(p.PortError):
                porter.procedure('/systemDependencyLayout/recordBuilderRva', {'sourceRva': 0x100, 'targetRva': 0x180})


class TemplateUuid(unittest.TestCase):
    PATH = '/ecsReadLayout/entityDefinitionUuidOffset'

    def porter(self, target=0, reader=True):
        profile = {'ecsReadLayout': {'entityDefinitionUuidOffset': 0, 'entityDefinitionPointer': 40,
                                    'entityManagerCount': 344, 'entityManagerTable': 392}}
        # The original entity-to-template reader: map lookup, bound, record slot, definition, UUID load.
        prefix = (bytes.fromhex('48 8D 8F 48 01 00 00 E8 00 00 00 00 48 3B 87 58 01 00 00 73 00 '
                                '48 8B 8F 88 01 00 00 48 8D 04 C1 48 85 C0 74 00 48 8B 00 '
                                '48 85 C0 74 00 48 8B 40 28'))
        at = len(prefix)
        old = ins(at, 'movups', 'xmm0, xmmword ptr [rax]', bytes.fromhex('0f1000'))
        new = None if target is None else ins(0x200, 'movups', 'xmm0, xmmword ptr [rax + %#x]' % target,
                                             bytes.fromhex('0f1040') + bytes([target]), 3, 1)
        images = FakeImages({(0x10, at): (old, new, 1.0, 0x20)})
        class Binary:
            img = prefix + old['b'] if reader else b'\xcc' * 128

            def func_of(self, rva):
                return 0x10

            def function_insns(self, rva):
                return [old]
        images.a = Binary()
        return p.Porter(profile, images, {'partialProfile': json.loads(json.dumps(profile))})

    def test_missing_or_unpaired_template_reader_refuses(self):
        for porter in (self.porter(reader=False), self.porter(target=None)):
            with self.assertRaises(p.PortError) as caught:
                porter.run([{'path': self.PATH, 'reason': 'original-layout-owner-consumer-not-established'}])
            self.assertIn(self.PATH, str(caught.exception))

    def test_template_reader_derives_instead_of_copying_the_old_offset(self):
        for target in (0, 16):
            porter = self.porter(target=target)
            result = porter.run([{'path': self.PATH, 'reason': 'original-layout-owner-consumer-not-established'}])
            self.assertEqual(result['ecsReadLayout']['entityDefinitionUuidOffset'], target)
            self.assertEqual(porter.evidence[0]['rule'], 'consumers')


def render(pattern, values, fill=0x90):
    """validate.py's pattern language rendered to bytes: holes from values, '??' as fill."""
    _, holes = p.compile_pattern(pattern)
    import re
    out, n = b'', 0
    for tok in re.findall(r'\{[^}]+\}|\?\?|[0-9A-Fa-f]{2}', pattern):
        if tok.startswith('{'):
            name, kind = tok[1:-1].split(':')
            out += values[name].to_bytes(1 if kind == 'd8' else 4, 'little')
        elif tok == '??':
            out += bytes([fill])
        else:
            out += bytes([int(tok, 16)])
    return out


class Binary:
    """The old exe as the rules read it: image bytes, .text bounds, function starts, decoded functions, callers."""

    def __init__(self, size=0x1000):
        self.img = bytearray(b'\xcc' * size)
        self.text_lo, self.text_hi = 0, size
        self.funcs, self.callers = {}, {}

    def put(self, at, raw):
        self.img[at:at + len(raw)] = raw

    def func_of(self, rva):
        starts = [s for s in self.funcs if s <= rva < s + 0x100]
        return starts[0] if starts else None

    def function_insns(self, start):
        return self.funcs.get(start, [])


SCENE = {'lock': 0x5d8, 'count': 0x4e8, 'entries': 0x4e0, 'uuid': 8, 'uuid_hi': 0x10, 'stride': 0x90}


class SceneRules(unittest.TestCase):
    """The Scene's fields a game update can move: the entry's UUID, state and ready state from the Scene's own
    ready-entry query (found by its code), the client's Scene from the load each call to that query passes it in."""

    PROFILE = {'target': 'enshrouded.exe', 'kfcFormat': 4,
               'ecsReadLayout': {'sceneEntriesPointerOffset': 0x4e0, 'sceneEntriesCountOffset': 0x4e8, 'sceneEntryStride': 0x90,
                                 'sceneEntryUuidOffset': 8, 'sceneEntryStateOffset': 0x18, 'sceneEntryReadyState': 5,
                                 'clientSceneOwnerOffset': 0x630},
               'ecsWriteLayout': {'sceneLockOffset': 0x5d8}}
    QUERY = 0x100

    def query(self, **values):
        v = dict(SCENE, **values)
        state, ready = v.pop('state', 0x18), v.pop('ready', 5)
        _, holes = p.compile_pattern(p.SCENE_QUERY)
        at = {name: off for name, _, off in holes}
        body = render(p.SCENE_QUERY, dict(v, ready_at=0))
        v['ready_at'] = len(body) + 1 - (at['ready_at'] + 1)  # the je lands on the state test after `jb rel8`
        body = render(p.SCENE_QUERY, v) + b'\x00'
        return body + bytes([0x80, 0x7a, state, ready]), self.QUERY + at['uuid'] - 3, self.QUERY + len(body)

    def porter(self, new_values, query=None, owner_load=True, profile=None):
        a = Binary()
        body, uuid_rva, state_rva = query or self.query()
        a.put(self.QUERY, body)
        old_uuid = ins(uuid_rva, 'xor', 'rcx, qword ptr [rdx + 8]', bytes.fromhex('48334a08'), 3, 1)
        old_state = ins(state_rva, 'cmp', 'byte ptr [rdx + 0x18], 5', bytes.fromhex('807a1805'), 2, 1, 3, 1)
        a.funcs[self.QUERY] = [old_uuid, old_state]
        caller = 0x400
        load = ins(caller, 'mov', 'rcx, qword ptr [rcx + 0x630]', bytes.fromhex('488b8930060000'), 3, 4)
        keep = ins(caller + 7, 'movaps', 'xmmword ptr [rsp + 0x40], xmm0', bytes.fromhex('0f29442440'), 4, 1)
        call = ins(caller + 12, 'call', hex(self.QUERY), b'\xe8' + bytes(4))
        a.funcs[caller] = ([load] if owner_load else []) + [keep, call]
        a.callers[self.QUERY] = [caller]
        n = new_values
        new_uuid = ins(0x2000, 'xor', 'rcx, qword ptr [rdx + %#x]' % n['uuid'], bytes.fromhex('48334a') + bytes([n['uuid']]), 3, 1)
        new_state = ins(0x2040, 'cmp', 'byte ptr [rdx + %#x], %d' % (n['state'], n['ready']),
                        bytes([0x80, 0x7a, n['state'], n['ready']]), 2, 1, 3, 1)
        new_load = ins(0x3000, 'mov', 'rcx, qword ptr [rcx + %#x]' % n['owner'], bytes.fromhex('488b89') + n['owner'].to_bytes(4, 'little'), 3, 4)
        images = FakeImages({(self.QUERY, uuid_rva): (old_uuid, new_uuid, 1.0, 0x2000),
                             (self.QUERY, state_rva): (old_state, new_state, 1.0, 0x2000),
                             (caller, caller): (load, new_load, 1.0, 0x3000)})
        images.a = a
        prof = json.loads(json.dumps(profile or self.PROFILE))
        return p.Porter(prof, images, {'partialProfile': json.loads(json.dumps(prof)), 'target': {'kfcFormat': 4}})

    def test_scene_fields_come_from_the_scene_query(self):
        porter = self.porter({'uuid': 8, 'state': 0x20, 'ready': 6, 'owner': 0x638})
        paths = ['/ecsReadLayout/sceneEntryUuidOffset', '/ecsReadLayout/sceneEntryStateOffset',
                 '/ecsReadLayout/sceneEntryReadyState', '/ecsReadLayout/clientSceneOwnerOffset']
        result = porter.run([{'path': x, 'reason': 'original-layout-consumer-changed-or-unresolved',
                              'failedConsumers': [{'sourceProcedureRva': 0x999, 'sourceInstructionRva': 0x999}]} for x in paths])
        self.assertEqual([result['ecsReadLayout'][x.rsplit('/', 1)[1]] for x in paths], [8, 0x20, 6, 0x638])
        self.assertEqual([e['rule'] for e in porter.evidence], ['scene-query'] * 3 + ['scene-owner'])

    def test_a_query_that_is_missing_or_disagrees_with_the_profile_refuses(self):
        new = {'uuid': 8, 'state': 0x18, 'ready': 5, 'owner': 0x630}
        for query in (self.query(stride=0x98), self.query(state=0x20), (b'\xcc' * 16, 0, 0)):
            with self.assertRaises(p.PortError) as caught:
                self.porter(new, query=query).run([{'path': '/ecsReadLayout/sceneEntryStateOffset', 'reason': 'x'}])
            self.assertIn('Scene', str(caught.exception))

    def test_a_partial_rcx_clobber_does_not_pass_the_scene_owner(self):
        porter = self.porter({'uuid': 8, 'state': 0x18, 'ready': 5, 'owner': 0x630})
        caller = 0x400
        porter.img.a.funcs[caller].insert(-1, ins(caller + 10, 'mov', 'ch, 0', bytes.fromhex('b500'), 0, 0, 1, 1))
        with self.assertRaises(p.PortError):
            porter.run([{'path': '/ecsReadLayout/clientSceneOwnerOffset', 'reason': 'x'}])

    def test_the_client_scene_owner_needs_the_load_and_a_client(self):
        new = {'uuid': 8, 'state': 0x18, 'ready': 5, 'owner': 0x630}
        server = json.loads(json.dumps(self.PROFILE))
        server['target'] = 'enshrouded_server.exe'
        for porter in (self.porter(new, owner_load=False), self.porter(new, profile=server)):
            with self.assertRaises(p.PortError):
                porter.run([{'path': '/ecsReadLayout/clientSceneOwnerOffset', 'reason': 'x'}])


class ItemRegistryRule(unittest.TestCase):
    """contextItemRegistryOffset: where the world context stores the ItemRegistry service its factory (the one function
    holding the hash of keen::ItemRegistryResource) returns."""

    PROFILE = {'target': 'enshrouded.exe', 'kfcFormat': 4, 'resourceLayout': {'contextItemRegistryOffset': 0x3e20}}
    FACTORY, CALLER = 0x300, 0x500

    def porter(self, store=0x3e20, new_store=0x3e70, factories=1):
        a = Binary()
        h = p.fnv1a32(p.ITEM_REGISTRY)
        a.funcs[self.FACTORY] = [ins(self.FACTORY + 0x10, 'mov', 'edx, %#x' % h, b'\xba' + h.to_bytes(4, 'little'), 0, 0, 1, 4)]
        a.put(self.FACTORY + 0x10, b'\xba' + h.to_bytes(4, 'little'))
        if factories == 2:
            a.funcs[0x700] = [ins(0x710, 'mov', 'edx, %#x' % h, b'\xba' + h.to_bytes(4, 'little'), 0, 0, 1, 4)]
            a.put(0x710, b'\xba' + h.to_bytes(4, 'little'))
        call = ins(self.CALLER, 'call', hex(self.FACTORY), b'\xe8' + bytes(4))
        old = ins(self.CALLER + 5, 'mov', 'qword ptr [r15 + %#x], rax' % store, bytes.fromhex('498987') + store.to_bytes(4, 'little'), 3, 4)
        a.funcs[self.CALLER] = [call, old]
        a.callers[self.FACTORY] = [self.CALLER]
        new = ins(0x2005, 'mov', 'qword ptr [r15 + %#x], rax' % new_store, bytes.fromhex('498987') + new_store.to_bytes(4, 'little'), 3, 4)
        images = FakeImages({(self.CALLER, self.CALLER + 5): (old, new, 1.0, 0x2000)})
        images.a = a
        images.type_facts = lambda e, name: (0x10, 72, p.fnv1a32(name))
        images.b = Binary()
        return p.Porter(json.loads(json.dumps(self.PROFILE)), images, {'partialProfile': json.loads(json.dumps(self.PROFILE))})

    def test_the_store_after_the_factory_call_gives_the_new_offset(self):
        porter = self.porter()
        result = porter.run([{'path': '/resourceLayout/contextItemRegistryOffset', 'reason': 'original-layout-owner-consumer-not-established'}])
        self.assertEqual(result['resourceLayout']['contextItemRegistryOffset'], 0x3e70)
        self.assertEqual(porter.evidence[0]['rule'], 'item-registry-store')

    def test_no_store_at_the_old_offset_or_no_single_factory_refuses(self):
        for porter in (self.porter(store=0x1d8), self.porter(factories=2)):
            with self.assertRaises(p.PortError):
                porter.run([{'path': '/resourceLayout/contextItemRegistryOffset', 'reason': 'x'}])


class TupleStackSlots(unittest.TestCase):
    """The tuple rule's users: a function's own stack slots ([rsp + d], [rbp + d] under a frame pointer) are never the
    world's program table, even when their offsets happen to be the group's old values."""

    OLD = {'id': 'x', 'kfcFormat': 4, 'serviceLayout': {'systemNormalBindingsOffset': 0x1718, 'systemNormalCountOffset': 0x1b18,
                                                       'systemAlternateBindingsOffset': 0x1b20, 'systemAlternateCountOffset': 0x1f20}}
    FIELDS = ('systemNormalBindingsOffset', 'systemNormalCountOffset', 'systemAlternateBindingsOffset', 'systemAlternateCountOffset')

    def porter(self):
        a = Binary(0x2000)
        table, frame, s = {}, 0x1000, self.OLD['serviceLayout']
        writer, locals_ = [], [ins(frame, 'lea', 'rbp, [rsp - 0x2b660]', bytes.fromhex('488dac24a049fdff'), 4, 4)]
        for k, field in enumerate(self.FIELDS):
            value = s[field]
            raw = bytes.fromhex('498982') + value.to_bytes(4, 'little')
            old = ins(0x100 + 8 * k, 'mov', 'qword ptr [r10 + %#x], rax' % value, raw, 3, 4)
            a.put(old['a'], raw)
            new = ins(0x2100 + 8 * k, 'mov', 'qword ptr [r10 + %#x], rax' % (value + 8), bytes.fromhex('498982') + (value + 8).to_bytes(4, 'little'), 3, 4)
            writer.append(old)
            table[(0x100, old['a'])] = (old, new, 1.0, 0x2100)
            raw = bytes.fromhex('0f2985') + value.to_bytes(4, 'little')
            local = ins(frame + 0x10 + 8 * k, 'movaps', 'xmmword ptr [rbp + %#x], xmm0' % value, raw, 3, 4)
            a.put(local['a'], raw)
            locals_.append(local)
            table[(frame, local['a'])] = (local, local, 1.0, frame)  # unchanged: a stack slot keeps its offset
        a.funcs = {0x100: writer, frame: locals_}
        images = FakeImages(table)
        images.a = a
        return p.Porter(json.loads(json.dumps(self.OLD)), images, {'partialProfile': json.loads(json.dumps(self.OLD)), 'target': {'kfcFormat': 4}})

    def test_a_frame_using_the_same_offsets_is_not_a_user(self):
        porter = self.porter()
        result = porter.run([{'path': '/serviceLayout/' + f, 'reason': 'original-layout-owner-consumer-not-established'} for f in self.FIELDS])
        self.assertEqual([result['serviceLayout'][f] for f in self.FIELDS], [0x1720, 0x1b20, 0x1b28, 0x1f28])
        self.assertTrue(all(e['tupleFunctions'] == ['0x100'] for e in porter.evidence))


def kfc_of(side, build, target):
    stem = Path(target).stem + '.kfc'
    for base in (os.environ.get('KILN_ENGINE_BINARIES'), os.environ.get('KILN_ENGINE_KFC_DIR')):
        if base and (Path(base) / ('%s-%s' % (side, build)) / stem).is_file():
            return Path(base) / ('%s-%s' % (side, build)) / stem
    return None


@unittest.skipUnless(os.environ.get('KILN_ENGINE_BINARIES') and os.environ.get('KILN_ENGINE_REBASE'),
                     'KILN_ENGINE_BINARIES (read-only exe copies) and KILN_ENGINE_REBASE (sfrebase) not set')
class Reproduce(unittest.TestCase):
    def test_kilns_ports_come_out_of_their_sources(self):
        base = Path(os.environ['KILN_ENGINE_BINARIES'])
        for new, old in PORTS:
            profile = json.loads((ROOT / 'sigdb/engine' / (old + '.json')).read_text())
            side, build = new.split('/')
            old_exe = base / ('%s-%s' % tuple(old.split('/'))) / profile['target']
            new_exe = base / ('%s-%s' % (side, build)) / profile['target']
            kfc = kfc_of(side, build, profile['target'])
            if not kfc:
                self.skipTest('no %s for %s (KILN_ENGINE_KFC_DIR)' % (Path(profile['target']).stem + '.kfc', new))
            with tempfile.TemporaryDirectory() as tmp:
                report, out = Path(tmp) / 'report.json', Path(tmp) / 'profile.json'
                done = subprocess.run([os.environ['KILN_ENGINE_REBASE'], str(old_exe), str(new_exe),
                                       str(ROOT / 'sigdb/engine' / (old + '.json')), 'enshrouded-%s-%s' % (side, build),
                                       str(report), str(kfc)], capture_output=True, text=True)
                self.assertIn(done.returncode, (0, 2), done.stderr)
                done = subprocess.run([sys.executable, '-I', str(Path(p.__file__)), '--profile',
                                       str(ROOT / 'sigdb/engine' / (old + '.json')), '--old', str(old_exe), '--new', str(new_exe),
                                       '--rebase', str(report), '--build', build, '--out', str(out)], capture_output=True, text=True)
                self.assertEqual(done.returncode, 0, done.stderr[-3000:])
                self.assertEqual(out.read_text(), (ROOT / 'sigdb/engine' / (new + '.json')).read_text(), new)


if __name__ == '__main__':
    unittest.main()

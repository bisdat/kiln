# SPDX-License-Identifier: MIT
"""Read-only signature and relationship regression on the measured client (never executes it)."""
import copy
import hashlib
import json
import os
import struct
import subprocess
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sigdb_check import Resolver, parse
from sides import merged
from peimg import Image

EXE = os.environ.get('KILN_GEMFORGE_EXE')
ROOT = Path(__file__).resolve().parents[3]
# The measured clients: where ui.gemforge.inspect's sites are and the layout values sigdb measures there (client
# 27054636 since 0.2.0-dev.32.7: the play data's local entity moved from +0x18 to +0x20, the rest is unchanged), and
# ui.gemforge.sources' sites (0.2.0-dev.32.14, lane gcx-gemforge): the selected view's frame slot (raw disp8) and the
# two price tests, which since client 27054636 sit right after a call of stations/client.UiAvailableCount ('avail').
SOURCES = {
    '5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77': {  # client 26430625: inline sum, esi
        'view': 0xe0, 'slot': 0xd243dc, 'upgrade': 0xd246cc, 'avail': None},
    '9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c': {  # client 27054636
        'view': 0xf0, 'slot': 0xd3c5f9, 'upgrade': 0xd3c919, 'avail': 0xd51cc0},
    '20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d': {  # client 27063612
        'view': 0xf0, 'slot': 0xd3c4a9, 'upgrade': 0xd3c7c9, 'avail': 0xd51b70},
    '12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33': {  # client 27093864
        'view': 0xf0, 'slot': 0xd3caf9, 'upgrade': 0xd3ce19, 'avail': 0xd52200},
    '598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6': {  # client 27234833
        'view': 0xf0, 'slot': 0xd3cd79, 'upgrade': 0xd3d099, 'avail': 0xd52480},
}
BUILDS = {
    '5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77': {  # client 26430625
        'rvas': {'GemForgeMenu': 0xcacb20, 'GemForgeLists': 0xcafac0, 'GemForgeCandidates': 0xd27cb0,
                 'GemForgeGrid': 0xcaefc0, 'GemForgeSourceRet': 0xcafbac, 'GemForgeSlotRet': 0xcaf59a,
                 'GemForgeScreenCall': 0xc61196, 'GemForgeListsCall': 0xcae1f4, 'GemForgeGemsCall': 0xcaff97,
                 'GemForgeWeaponsCall': 0xcaffd3, 'GemForgeEnd': 0xcaeece},
        'local': 0x18},
    '9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c': {  # client 27054636
        'rvas': {'GemForgeMenu': 0xcc4d00, 'GemForgeLists': 0xcc7d70, 'GemForgeCandidates': 0xd3fff0,
                 'GemForgeGrid': 0xcc7270, 'GemForgeSourceRet': 0xcc7e5c, 'GemForgeSlotRet': 0xcc784a,
                 'GemForgeScreenCall': 0xc714a6, 'GemForgeListsCall': 0xcc64ca, 'GemForgeGemsCall': 0xcc8247,
                 'GemForgeWeaponsCall': 0xcc8283, 'GemForgeEnd': 0xcc7195},
        'local': 0x20},
    '20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d': {  # client 27063612
        'rvas': {'GemForgeMenu': 0xcc4b90, 'GemForgeLists': 0xcc7c00, 'GemForgeCandidates': 0xd3fea0,
                 'GemForgeGrid': 0xcc7100, 'GemForgeSourceRet': 0xcc7cec, 'GemForgeSlotRet': 0xcc76da,
                 'GemForgeScreenCall': 0xc71336, 'GemForgeListsCall': 0xcc635a, 'GemForgeGemsCall': 0xcc80d7,
                 'GemForgeWeaponsCall': 0xcc8113, 'GemForgeEnd': 0xcc7025},
        'local': 0x20},
    '12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33': {  # client 27093864
        'rvas': {'GemForgeMenu': 0xcc51d0, 'GemForgeLists': 0xcc8240, 'GemForgeCandidates': 0xd404f0,
                 'GemForgeGrid': 0xcc7740, 'GemForgeSourceRet': 0xcc832c, 'GemForgeSlotRet': 0xcc7d1a,
                 'GemForgeScreenCall': 0xc71936, 'GemForgeListsCall': 0xcc699a, 'GemForgeGemsCall': 0xcc8717,
                 'GemForgeWeaponsCall': 0xcc8753, 'GemForgeEnd': 0xcc7665},
        'local': 0x20},
    '598f0973a2bc5752f0e9ce1f70a5fccbe1387f9b9a0a19100b8aa80dabdf21d6': {  # client 27234833
        'rvas': {'GemForgeMenu': 0xcc5450, 'GemForgeLists': 0xcc84c0, 'GemForgeCandidates': 0xd40770,
                 'GemForgeGrid': 0xcc79c0, 'GemForgeSourceRet': 0xcc85ac, 'GemForgeSlotRet': 0xcc7f9a,
                 'GemForgeScreenCall': 0xc71bb6, 'GemForgeListsCall': 0xcc6c1a, 'GemForgeGemsCall': 0xcc8997,
                 'GemForgeWeaponsCall': 0xcc89d3, 'GemForgeEnd': 0xcc78e5},
        'local': 0x20},
}

@unittest.skipUnless(EXE, 'set KILN_GEMFORGE_EXE to a measured client file (26430625, 27054636, 27063612, 27093864 or 27234833)')
class GemForgeSignatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sha = hashlib.sha256(Path(EXE).read_bytes()).hexdigest()
        if cls.sha not in BUILDS:
            raise unittest.SkipTest(f'{EXE} is no measured client')
        cls.build = BUILDS[cls.sha]
        cls.image = Image(EXE)
        cls.doc = merged(ROOT / 'sigdb/symbols/client.json')
        cls.resolved = Resolver(cls.image, cls.doc).run()

    def resolve(self, doc):
        return Resolver(self.image, doc).run()

    def test_measured_unique_symbols_and_relationships(self):
        symbols, constants, features = self.resolved
        self.assertTrue(features.get('ui.gemforge.inspect'))
        resolver = Resolver(self.image, self.doc)
        definitions = json.loads((ROOT / 'sigdb/symbols/client.d/gemforge.json').read_text())
        needed = set(definitions['features']['ui.gemforge.inspect']['symbols'])
        for name, definition in definitions['symbols'].items():
            if name not in needed:
                continue  # ui.gemforge.sources' sites: their own feature (test_sources_sites_view_slot_and_count_calls)
            for strategy in definition['find']:
                lo, hi = resolver.text_lo, resolver.text_hi
                if 'scope' in strategy:
                    lo = symbols[strategy['scope']['symbol']]['rva']
                    hi = min(hi, lo + strategy['scope']['size'])
                self.assertEqual(1, len(resolver.scan(parse(strategy['pattern'])[0], lo, hi)), name)
        for name, rva in self.build['rvas'].items():
            self.assertEqual(rva, symbols['ui/' + name]['rva'], name)
        for name, value in {'ui/gemforge.sockets': 0x6b40, 'ui/gemforge.socketCount': 0x6b48,
                            'ui/gemforge.selected': 0x10, 'ui/gemforge.weapon': 0x18, 'ui/gemforge.arrayCount': 8,
                            'ui/play.localEntity': self.build['local'], 'ui/play.models': 0x3060,
                            'ui/play.modelsCount': 0x3068, 'ui/model.stride': 0x8f70}.items():
            self.assertEqual(value, constants[name]['value'], name)
            if name != 'ui/model.stride':
                self.assertIn('captures', constants[name]['source'], name)  # the build's own, not a fixed number

    def test_hash_screen_switch_and_all_direct_call_edges(self):
        self.assertIn(self.sha, BUILDS)
        symbols, constants, _ = self.resolved
        def at(name): return symbols['ui/' + name]['rva']
        index = self.image.img[constants['ui/gemforge.switchMap']['value'] + 45 - 22]
        self.assertEqual(4, index)
        target = struct.unpack_from('<I', self.image.img, constants['ui/gemforge.switchTargets']['value'] + index * 4)[0]
        self.assertEqual(at('GemForgeScreenCall'), target)
        for site, callee, back in [('GemForgeScreenCall', 'GemForgeMenu', 0), ('GemForgeListsCall', 'GemForgeLists', 0),
                                   ('GemForgeGemsCall', 'GemForgeGrid', 0), ('GemForgeWeaponsCall', 'GemForgeGrid', 0),
                                   ('GemForgeSourceRet', 'GemForgeCandidates', 5), ('GemForgeSlotRet', 'ItemSlot', 5)]:
            address = at(site) - back
            self.assertEqual(0xe8, self.image.img[address])
            self.assertEqual(at(callee), address + 5 + struct.unpack_from('<i', self.image.img, address + 1)[0], site)

    @unittest.skipUnless(os.environ.get('KILN_FPTOOL'), 'set KILN_FPTOOL to verify the core ABI fingerprint')
    def test_core_fingerprint_matches_raw_hook_guard(self):
        request = Path(os.environ['KILN_GEMFORGE_SCRATCH']) / 'gemforge-fp-request.json'
        grid = self.build['rvas']['GemForgeGrid']
        request.write_text(json.dumps({'rvas': [grid]}))
        result = json.loads(subprocess.check_output([os.environ['KILN_FPTOOL'], EXE, str(request)], text=True))
        fp = result['rvas'][hex(grid)]
        self.assertEqual('ok', fp['result'])
        self.assertEqual(['rcx', 'rdx', 'r8', 'r9'], fp['reads'])
        self.assertEqual(['xmm0', 'xmm2', 'xmm3'], fp['passes'])
        self.assertEqual(['0x30'], fp['stack'])
        self.assertEqual([], fp['indirect'])
        self.assertEqual('rax', fp['ret'])
        self.assertEqual(300, fp['insns'])
        self.assertTrue(fp['truncated'])

    def test_sources_sites_view_slot_and_count_calls(self):
        """ui.gemforge.sources: each strategy unique in its scope where it matches; the price tests where measured; on
        the call shape the five bytes before each are a call of UiAvailableCount (what the hook proves at install);
        the resolve copy's last movsd stores at the captured slot + 0x40 (the hook's check of its view slot)."""
        symbols, constants, features = self.resolved
        want = SOURCES[self.sha]
        self.assertTrue(features.get('ui.gemforge.sources'))
        resolver = Resolver(self.image, self.doc)
        definitions = json.loads((ROOT / 'sigdb/symbols/client.d/gemforge.json').read_text())
        for name in ('ui/GemForgeAffordSlot', 'ui/GemForgeAffordUpgrade', 'ui/GemForgeSelectResolve', '@ui/GemForgeActions.call'):
            matched = 0
            for strategy in definitions['symbols'][name]['find']:
                lo = symbols[strategy['scope']['symbol']]['rva']
                hits = resolver.scan(parse(strategy['pattern'])[0], lo, lo + strategy['scope']['size'])
                self.assertLessEqual(len(hits), 1, name)
                matched += len(hits)
            self.assertEqual(1, matched, f'{name}: exactly one strategy matches once')
        self.assertEqual(want['slot'], symbols['ui/GemForgeAffordSlot']['rva'])
        self.assertEqual(want['upgrade'], symbols['ui/GemForgeAffordUpgrade']['rva'])
        self.assertEqual(want['view'], constants['ui/gemforge.selectedView']['value'])
        self.assertIn('captures', constants['ui/gemforge.selectedView']['source'])
        for site in ('slot', 'upgrade'):
            call = want[site] - 5
            if want['avail'] is None:
                self.assertNotEqual(0xe8, self.image.img[call], site)  # client 26430625: no call before the test
                continue
            self.assertEqual(want['avail'], symbols['stations/client.UiAvailableCount']['rva'])
            self.assertEqual(0xe8, self.image.img[call], site)
            self.assertEqual(want['avail'], call + 5 + struct.unpack_from('<i', self.image.img, call + 1)[0], site)
        resolve = symbols['ui/GemForgeSelectResolve']['rva']
        view = struct.unpack('<b', bytes([want['view']]))[0]
        self.assertEqual(bytes.fromhex('f20f104240f20f1145') + bytes([(view + 0x40) & 0xff]), self.image.img[resolve - 10:resolve])
        # since 0.2.0-dev.32.16 that last store is a capture of the build (the core holds the feature unless it is the
        # view slot + ui/view.stride - 8), not bytes compiled into Kiln
        self.assertEqual((view + 0x40) & 0xff, constants['ui/gemforge.selectedViewLast']['value'])
        self.assertIn('captures', constants['ui/gemforge.selectedViewLast']['source'])

    def test_sources_layout_is_the_builds(self):
        """ui.gemforge.sources reads and writes the view and the selection at sigdb's offsets (0.2.0-dev.32.16): each is
        what kiln.ui.values compiled in before (0.2.0-dev.32.13) on this build. The selection and the view's item,
        count, item entity, level and rarity are captures; the key's page (+0), slot (+4) and the stride (0x48) are
        fixed values the hooked resolve loop's own pattern pins (cmp [rdx], eax; cmp [rdx+4], r10b; add rdx, 0x48)."""
        _, constants, features = self.resolved
        self.assertTrue(features.get('ui.gemforge.sources'))
        old = {'ui/gemforge.selected': 0x10, 'ui/view.inventoryPage': 0, 'ui/view.slotIndex': 4, 'ui/view.item': 8,
               'ui/view.count': 0x10, 'ui/view.pide': 0x14, 'ui/view.level': 0x24, 'ui/view.rarity': 0x2c,
               'ui/view.stride': 0x48}
        listed = set(self.doc['features']['ui.gemforge.sources']['constants'])
        for name, value in old.items():
            self.assertIn(name, listed, name)
            self.assertTrue(constants[name]['ok'], name)
            self.assertEqual(value, constants[name]['value'], name)
            if name not in ('ui/view.inventoryPage', 'ui/view.slotIndex', 'ui/view.stride'):
                self.assertIn('captures', constants[name]['source'], name)
        pattern = self.doc['symbols']['ui/GemForgeSelectResolve']['find'][0]['pattern']
        for pinned in ('39 02 75 ?? 44 38 52 04', '48 83 C2 48'):
            self.assertIn(pinned, pattern)

    def test_lost_resolve_holds_only_sources(self):
        """The resolve's pattern carries ui/gemforge.selectedViewLast: a build where it does not match holds
        ui.gemforge.sources and no other feature."""
        _, _, base = self.resolved
        doc = copy.deepcopy(self.doc)
        doc['symbols']['ui/GemForgeSelectResolve']['find'] = [{'pattern': 'DE AD BE EF 11 22 33 44 55 66 77 88'}]
        _, constants, after = self.resolve(doc)
        self.assertFalse(constants['ui/gemforge.selectedViewLast']['ok'])
        self.assertEqual({'ui.gemforge.sources'}, {n for n in base if base[n] != after.get(n)})

    def test_count_call_elsewhere_disables_sources(self):
        """A price test whose call is not the named function's: the hole's capture disagrees with that symbol, which fails
        (with every feature that needs it), so ui.gemforge.sources is off. The core proves the call target again from the
        exe file before hooking (ui_values_sources.cpp src_calls_avail)."""
        if SOURCES[self.sha]['avail'] is None:
            self.skipTest('client 26430625 has no count call')
        doc = copy.deepcopy(self.doc)
        for name in ('ui/GemForgeAffordSlot', 'ui/GemForgeAffordUpgrade'):
            for strategy in doc['symbols'][name]['find']:
                strategy['pattern'] = strategy['pattern'].replace('stations/client.UiAvailableCount:rel32', 'ui/GemForgeGrid:rel32')
        symbols, _, features = self.resolve(doc)
        self.assertFalse(features.get('ui.gemforge.sources'))
        self.assertFalse(symbols['ui/GemForgeGrid']['ok'])
        self.assertRegex(symbols['ui/GemForgeGrid']['error'], 'captures disagree|vs captured')

    def test_conflicting_call_edge_disables_feature(self):
        doc = copy.deepcopy(self.doc)
        edge = doc['symbols']['ui/GemForgeSourceRet']['find'][0]
        edge['pattern'] = edge['pattern'].replace('ui/GemForgeCandidates:rel32', 'ui/GemForgeMenu:rel32')
        _, _, features = self.resolve(doc)
        self.assertFalse(features.get('ui.gemforge.inspect'))

    def test_conflicting_layout_capture_disables_feature(self):
        doc = copy.deepcopy(self.doc)
        doc['constants']['ui/gemforge.sockets']['value'] = 0x6b50
        _, _, features = self.resolve(doc)
        self.assertFalse(features.get('ui.gemforge.inspect'))

if __name__ == '__main__':
    unittest.main()

"""NSP script --code-plugin: the files it takes, the builds it refuses, and the folder of rewritten plugins and signed code pages it hands to build_ipa.sh. The two starts in the Mac host are
stood in for by the captures they write; test_code_plugins.py runs the host's side."""
import importlib.util
import json
import os
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO / 'dm/games'))
spec = importlib.util.spec_from_file_location('build_ipa_from_nsp', REPO / 'scripts/build_ipa_from_nsp.py')
if spec is None or spec.loader is None: raise ImportError('scripts/build_ipa_from_nsp.py')
nsp = importlib.util.module_from_spec(spec); spec.loader.exec_module(nsp)
sys.path.insert(0, str(REPO / 'dm/tools'))
import code_plugins as cp

PAGE = 0x4000
LAYOUT = 'module\tmain\t4000\t8000\tAA\tgame\nmodule\tsubsdk9\tc000\t8000\tBB\tplugin\nlen\t18000\n'


class CodePlugin(unittest.TestCase):
    def setUp(self):
        td = tempfile.TemporaryDirectory(); self.addCleanup(td.cleanup)
        self.tmp = Path(td.name).resolve()
        self.game, self.patched, self.work, self.logs = (self.tmp / x for x in ('game', 'patched', 'work', 'logs'))
        for d in (self.game / 'ExeFS', self.patched, self.work, self.logs): d.mkdir(parents=True)
        (self.patched / 'main.fixups.tsv').write_text('# TEXT_END\t4000\n')
        (self.patched / 'main.changed.tsv').write_text('# words\n')
        self.plugin = self.nso('subsdk9')
        self.starts, self.hosts, self.said = [], [], []
        self.g = types.SimpleNamespace(id='0100000000010000', get=lambda k, d='': self.layout.get(k, d)); self.layout = {}
        self.repo = self.tmp / 'repo'; (self.repo / 'dm/host').mkdir(parents=True)
        for n in (*nsp.kept_boots.EXL_HOST, 'hle_audio.c'): (self.repo / 'dm/host' / n).write_text(n)
        self.mod = self.tmp / 'mods/a'; self.mod.mkdir(parents=True); (self.mod / 'settings.ini').write_text('a=1')
        keep = mock.patch.object(nsp.kept_boots, 'FOLDER', str(self.tmp / 'kept')); keep.start(); self.addCleanup(keep.stop)

    def nso(self, name, magic=b'NSO0'):
        p = self.tmp / 'mod' / name; p.parent.mkdir(exist_ok=True); p.write_bytes(magic + bytes(0x100)); return p

    def refused(self, call, text):
        with self.assertRaises(nsp.BuildError) as e: call()
        self.assertIn(text, str(e.exception))

    def test_files(self):
        self.assertEqual(nsp.code_plugin_files(None), [])
        first = self.nso('subsdk8')
        self.assertEqual(nsp.code_plugin_files([str(self.plugin), str(first)]), [self.plugin, first])
        self.refused(lambda: nsp.code_plugin_files([str(self.nso('main'))]), 'subsdk<N>')
        self.refused(lambda: nsp.code_plugin_files([str(self.tmp / 'subsdk7')]), 'no such file')
        self.refused(lambda: nsp.code_plugin_files([str(self.nso('subsdk6', b'NRO0'))]), 'not an NSO')
        self.refused(lambda: nsp.code_plugin_files([str(self.plugin), str(self.plugin)]), 'two plugins')

    def sign(self, rc=0, second=None):
        def prepare(cmd, log, env=None, **kw):
            out = Path(cmd[-1]) / 'exefs/nxnative'; out.mkdir()
            self.assertEqual((Path(cmd[-1]) / 'exefs/subsdk9').read_bytes(), self.plugin.read_bytes())
            (out / 'subsdk9.patched.bin').write_bytes(b'rewritten' + self.plugin.read_bytes()); (out / 'subsdk9.fixups.tsv').write_text('# TEXT_END\t4000\n')

        def boot(host, patched, henv, rd, log, secs, **kw):
            log.write_text('the host\n'); self.starts.append(henv)
            if rc: return rc
            cap, base = Path(henv['DM_EXL_CAPTURE']), int(henv['DM_EXL_BASE'], 16)
            page = b'\x1f\x20\x03\xd5' * (PAGE // 4)
            if second and len(self.starts) % 2 == 0: page = second + page[len(second):]
            (cap / 'capture.tsv').write_text(f'# CODE_PLUGINS 1\nbase\t{base:x}\n{LAYOUT}page\tmain\t0\nend\n'); (cap / 'capture.bin').write_bytes(page)
            return 0
        with mock.patch.multiple(nsp, run=prepare, boot_mac=boot, build_mac_host=lambda *a: self.hosts.append(1) or self.tmp / 'dmhost', say=self.said.append, capture_shmap=lambda g, rd: rd / 'shader_map.tsv',
                                 uses_jit=lambda d: False), mock.patch.object(nsp.rfs, 'source', lambda d: d / 'RomFS'):
            return nsp.sign_code_plugins('python3', self.repo, [self.plugin], self.game, self.patched, self.work, dict(os.environ, DM_EXL_SIGNED='/x', DM_CODE_PLUGINS='0'), self.logs, self.g, str(self.mod))

    def test_folder_for_the_app(self):
        out = self.sign()
        self.assertEqual({f.name for f in out.iterdir()}, {'code_plugins.tsv', 'code_plugins.bin', 'subsdk9.patched.bin', 'subsdk9.fixups.tsv', 'main.changed.tsv'})
        self.assertEqual([int(e['DM_EXL_BASE'], 16) for e in self.starts], list(cp.CAPTURE_BASES))
        for e in self.starts:
            self.assertNotIn('DM_EXL_SIGNED', e); self.assertNotIn('DM_CODE_PLUGINS', e)
            self.assertTrue(e['DM_ROMFS_OVERLAY'].endswith(f':{self.mod}'))

    def content(self): return {f.name: f.read_bytes() for f in (self.work / 'code_plugins').iterdir()}
    def records(self): return sorted((self.tmp / 'kept' / self.g.id / 'checks').glob('*.json'))

    def test_the_same_inputs_start_nothing_again(self):
        self.sign(); first = self.content()
        self.work = self.tmp / 'work2'; self.work.mkdir()
        copy = self.tmp / 'job2/a'; copy.mkdir(parents=True); (copy / 'settings.ini').write_text('a=1'); self.mod = copy
        (self.repo / 'dm/host/hle_audio.c').write_text('another engine')
        self.sign()
        self.assertEqual((len(self.starts), len(self.hosts)), (2, 1))
        self.assertEqual(self.content(), first)
        self.assertIn('the game is not started', self.said[-1])

    def test_every_input_starts_them_again(self):
        self.sign()
        changes = {'game code': lambda: (self.patched / 'main.patched.bin').write_bytes(b'x'), 'refused words': lambda: (self.patched / 'main.changed.tsv').write_text('# other\n'),
                   'plugin': lambda: self.plugin.write_bytes(b'NSO0' + b'\1' * 0x100), 'mod setting': lambda: (self.mod / 'settings.ini').write_text('a=2'),
                   'memory layout': lambda: self.layout.update(mem_alias='0x80000000')}
        changes.update({n: lambda n=n: (self.repo / 'dm/host' / n).write_text('changed') for n in nsp.kept_boots.EXL_HOST})
        for n, (what, change) in enumerate(changes.items()):
            change(); self.sign()
            self.assertEqual(len(self.starts), 2 * (n + 2), what)

    def test_only_two_starts_that_agree_are_kept(self):
        self.refused(lambda: self.sign(rc=6), 'did not finish their start'); self.starts.clear()
        self.refused(lambda: self.sign(second=b'\x01\x02\x03\x04'), 'code plugins:')
        self.assertEqual(self.records(), [])

    def test_a_damaged_record_starts_them_again(self):
        self.sign(); good = json.loads(self.records()[0].read_text())
        for bad in ('{', json.dumps(dict(good, starts=5)), json.dumps(dict(good, starts=good['starts'][:1])), json.dumps(dict(good, starts=[dict(s, pages='AAAA') for s in good['starts']])),
                    json.dumps(dict(good, starts=[dict(s, table=s['table'].replace('end\n', '')) for s in good['starts']]))):
            self.starts.clear(); self.records()[0].write_text(bad); self.sign()
            self.assertEqual(len(self.starts), 2, bad[:80])
        self.starts.clear(); self.sign(); self.assertEqual(self.starts, [])

    def test_the_host_files_of_the_key_exist(self):
        for n in nsp.kept_boots.EXL_HOST: self.assertTrue((REPO / 'dm/host' / n).is_file(), n)

    def test_a_start_that_fails_or_varies(self):
        self.refused(lambda: self.sign(rc=6), 'did not finish their start')
        self.starts.clear()
        self.refused(lambda: self.sign(second=b'\x01\x02\x03\x04'), 'code plugins:')

    def test_games_it_is_not_for(self):
        (self.patched / 'subsdk9.fixups.tsv').write_text('# TEXT_END\t4000\n')
        self.refused(self.sign, 'has a module of the name')
        (self.patched / 'main.fixups.tsv').write_text('# ARCH\t32\n')
        self.refused(self.sign, '32-bit')


if __name__ == '__main__':
    unittest.main()

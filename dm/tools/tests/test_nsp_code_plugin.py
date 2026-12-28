"""NSP script --code-plugin: the files it takes, the builds it refuses, and the folder of rewritten plugins and signed code pages it hands to build_ipa.sh. The two starts in the Mac host are
stood in for by the captures they write; test_code_plugins.py runs the host's side."""
import importlib.util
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
        self.starts = []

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
            (out / 'subsdk9.patched.bin').write_bytes(b'rewritten'); (out / 'subsdk9.fixups.tsv').write_text('# TEXT_END\t4000\n')

        def boot(host, patched, henv, rd, log, secs, **kw):
            log.write_text('the host\n'); self.starts.append(henv)
            if rc: return rc
            cap, base = Path(henv['DM_EXL_CAPTURE']), int(henv['DM_EXL_BASE'], 16)
            page = b'\x1f\x20\x03\xd5' * (PAGE // 4)
            if second and len(self.starts) == 2: page = second + page[len(second):]
            (cap / 'capture.tsv').write_text(f'# CODE_PLUGINS 1\nbase\t{base:x}\n{LAYOUT}page\tmain\t0\nend\n'); (cap / 'capture.bin').write_bytes(page)
            return 0
        with mock.patch.multiple(nsp, run=prepare, boot_mac=boot, build_mac_host=lambda *a: self.tmp / 'dmhost', capture_shmap=lambda g, rd: rd / 'shader_map.tsv',
                                 uses_jit=lambda d: False, rfs=types.SimpleNamespace(source=lambda d: d / 'RomFS')):
            return nsp.sign_code_plugins('python3', REPO, [self.plugin], self.game, self.patched, self.work, dict(os.environ, DM_EXL_SIGNED='/x', DM_CODE_PLUGINS='0'), self.logs, None, '/mods/a')

    def test_folder_for_the_app(self):
        out = self.sign()
        self.assertEqual({f.name for f in out.iterdir()}, {'code_plugins.tsv', 'code_plugins.bin', 'subsdk9.patched.bin', 'subsdk9.fixups.tsv', 'main.changed.tsv'})
        self.assertEqual([int(e['DM_EXL_BASE'], 16) for e in self.starts], list(cp.CAPTURE_BASES))
        for e in self.starts:
            self.assertNotIn('DM_EXL_SIGNED', e); self.assertNotIn('DM_CODE_PLUGINS', e)
            self.assertTrue(e['DM_ROMFS_OVERLAY'].endswith(':/mods/a'))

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

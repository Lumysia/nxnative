"""The signed code pages of code plugins (dm/tools/code_plugins.py) and the host that starts plugins on them (dm/host/hle_exl_pages.c)."""
from pathlib import Path
import os
import platform
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO / 'dm/tools'))
import code_plugins as cp

A, B = cp.CAPTURE_BASES
LEN = 0x100000


class Captures(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def capture(self, name, base, words, pages=(0x4000,), end=True, modules=('main', 'subsdk9')):
        d = self.root / name
        d.mkdir()
        rows = ['# CODE_PLUGINS 1', f'base\t{base:x}']
        rows += [f'module\t{m}\t{0x10000 + i * 0x20000:x}\t1c000\t{i:032x}\t{"plugin" if m.startswith("subsdk") else "game"}' for i, m in enumerate(modules)]
        rows += [f'len\t{LEN:x}'] + [f'page\tmain\t{p:x}' for p in pages] + (['end'] if end else [])
        (d / 'capture.tsv').write_text('\n'.join(rows) + '\n')
        page = bytearray(b'\x1f\x20\x03\xd5' * (cp.PAGE // 4))
        for off, fmt, v in words:
            struct.pack_into(fmt, page, off, v)
        (d / 'capture.bin').write_bytes(bytes(page) * len(pages))
        return d

    def test_same_words_hold_at_any_address(self):
        w = [(0x10, '<I', 0x14000040)]
        r = cp.make_set(self.capture('a', A, w), self.capture('b', B, w), self.root / 'out')
        self.assertEqual((r['pages'], r['addresses'], r['plugins']), (1, 0, ['subsdk9']))
        self.assertIn('base\tany\n', (self.root / 'out/code_plugins.tsv').read_text())
        self.assertEqual((self.root / 'out/code_plugins.bin').stat().st_size, cp.PAGE)

    def test_addresses_are_made_for_each_base(self):
        for off in (0x20, 0x34):   # exlaunch's literals are 4-byte aligned
            with self.subTest(off=off):
                out = self.root / f'out{off}'
                cp.make_set(self.capture(f'a{off}', A, [(off, '<Q', A + 0x30040)]), self.capture(f'b{off}', B, [(off, '<Q', B + 0x30040)]), out)
                data = (out / 'code_plugins.bin').read_bytes()
                self.assertEqual(len(data), cp.PAGE * len(cp.BASES))
                for i, base in enumerate(cp.BASES):
                    self.assertEqual(struct.unpack_from('<Q', data, i * cp.PAGE + off)[0], base + 0x30040)

    def refuses(self, a, b, text):
        with self.assertRaisesRegex(cp.PluginError, text):
            cp.make_set(a, b, self.root / 'out')

    def test_refuses_what_differs_between_starts(self):
        self.refuses(self.capture('a', A, [(0x20, '<Q', 0x104000000)]), self.capture('b', B, [(0x20, '<Q', 0x105000000)]), r'main\+0x4020')
        self.refuses(self.capture('c', A, [(0x20, '<Q', A + LEN)]), self.capture('d', B, [(0x20, '<Q', B + LEN)]), r'main\+0x4020')
        self.refuses(self.capture('e', A, []), self.capture('f', B, [], pages=(0x4000, 0x8000)), r'main\+0x8000')
        self.refuses(self.capture('g', A, []), self.capture('h', B, [], end=False), 'did not finish')
        self.refuses(self.capture('i', A, []), self.capture('j', B, [], modules=('main', 'subsdk8')), 'different modules')
        self.refuses(self.root / 'none', self.root / 'none', 'missing')

    def test_bases_fit_an_address_space_of_512_gb(self):
        self.assertNotEqual(A & 0xFFFFFFFF, B & 0xFFFFFFFF)
        for b in (*cp.BASES, A, B):
            self.assertEqual(b % cp.PAGE, 0)
            self.assertLessEqual(b + (1 << 30), 0x7FC0000000)
        gb = 1 << 30
        for at in range(0x7000000000, 0x7D00000000, gb):   # two 12 GB blocks, each over as many bases as one can cover
            self.assertLessEqual(sum(at < b + gb and b < at + 12 * gb for b in cp.BASES), 2)

    def test_pages_without_addresses_are_kept_once(self):
        a, b = (self.capture(n, base, [], pages=(0x4000, 0x8000)) for n, base in (('a', A), ('b', B)))
        for d, base in ((a, A), (b, B)):
            data = bytearray((d / 'capture.bin').read_bytes())
            struct.pack_into('<Q', data, 0x40, base + 0x30000)
            (d / 'capture.bin').write_bytes(data)
        cp.make_set(a, b, self.root / 'out')
        data = (self.root / 'out/code_plugins.bin').read_bytes()
        self.assertEqual(len(data), cp.PAGE * (1 + len(cp.BASES)))
        self.assertEqual(struct.unpack_from('<Q', data, cp.PAGE * 2 + 0x40)[0], cp.BASES[1] + 0x30000)
        rows = (self.root / 'out/code_plugins.tsv').read_text()
        self.assertIn('page\tmain\t4000\tbase\npage\tmain\t8000\tany\n', rows)


@unittest.skipUnless(sys.platform == 'darwin' and platform.machine() == 'arm64' and shutil.which('clang'), 'runs code on an Apple-silicon Mac')
class HostTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        cls.exe = cls.root / 't_exl_pages'
        host = REPO / 'dm/host'
        subprocess.run(['clang', '-O1', '-g', '-Wall', '-Werror', '-Wno-unused-function', '-I', host / 'tests/memory_profile', '-I', host, '-framework', 'CoreFoundation',
                        '-o', cls.exe, host / 'tests/t_exl_pages.c'], check=True)

    def start(self, how, folder, variant, **env):
        folder.mkdir(parents=True, exist_ok=True)
        e = {k: v for k, v in os.environ.items() if not k.startswith('DM_')}
        return subprocess.run([self.exe, how, folder, variant], env={**e, **env}, capture_output=True, text=True, timeout=60)

    def make(self, name, variant='same', bases=cp.BASES):
        d = self.root / name
        for i, base in enumerate(cp.CAPTURE_BASES):
            cap = d / f'start{i}'
            r = self.start('capture', cap, variant, DM_EXL_CAPTURE=str(cap), DM_EXL_BASE=hex(base))
            self.assertEqual(r.returncode, 0, r.stderr)
        made = cp.make_set(d / 'start0', d / 'start1', d / 'set', bases)
        return made, d / 'set'

    def play(self, pages, variant):
        r = self.start('run', self.root / f'run-{pages.parent.name}-{variant}', variant, DM_EXL_SIGNED=str(pages))
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout

    def test_the_same_start_gets_its_hooks(self):
        made, pages = self.make('same')
        self.assertEqual((made['pages'], made['addresses'], made['refused']), (3, 1, [('main', 0x100)]))
        self.assertEqual(self.play(pages, 'same'), 'event subsdk9 started\nnear 101 far 102 plain 3 next 4 sdk 10\n')

    def test_the_next_free_address_is_used(self):
        _, pages = self.make('second', bases=(0x4000, cp.BASES[0]))
        self.assertIn('near 101 far 102', self.play(pages, 'same'))

    def test_any_other_start_leaves_the_game_as_it_is(self):
        _, pages = self.make('other')
        for variant, why in (('idle', 'when it was built'), ('extra', 'which it did not when it was built')):
            with self.subTest(variant=variant):
                out = self.play(pages, variant)
                self.assertRegex(out, rf'^event subsdk9 .*{why}\n')
                self.assertIn('near 1 far 2 plain 3 next 4 sdk 9', out)

    def test_no_free_address_runs_the_game_alone(self):
        _, pages = self.make('nowhere', bases=(0x4000,))
        out = self.play(pages, 'same')
        self.assertIn('is free', out)
        self.assertIn('no plugin', out)

    def test_a_start_that_varies_is_refused_at_build_time(self):
        with self.assertRaisesRegex(cp.PluginError, r'main\+0x8'):
            self.make('heap', 'heap')


if __name__ == '__main__':
    unittest.main()

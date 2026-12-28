"""Check boots kept across build folders and engine versions (dm/tools/kept_boots.py), through the NSP script's own checks with a stand-in for the Mac host."""
import shutil
import unittest
from unittest import mock

from dm.tools.tests import test_nsp_incremental as base
from dm.tools.tests.test_nsp_incremental import BID2, REPO, TID, game, nso, nsp

NNMAIN = '[dm] >>> nnMain\n'
TABLE = '# alias region 0x1000000000; offset\tsize\treturns to\tmapped\tfirst opened\tend\tvia\n0x4000000\t0x1000000\tmain+0x10\t0\t-\t-\t0\n'


class KeptBoots(base.Base):
    def setUp(self):
        super().setUp()
        patch = mock.patch.object(nsp.kept_boots, 'FOLDER', str(self.tmp / 'kept')); patch.start(); self.addCleanup(patch.stop)
        with (self.src / 'game.tsv').open('a') as f: f.write('mem_alias\t0x80000000\nmem_reserve\t0x140000000\nmem_stack\t0x10000000\napp_pool\t0xc8000000\n')
        self.boots, self.builds, self.env = 0, 0, {}

    def check(self, name, text, table=TABLE, rc=None, rewrite='a'):   # one build in a folder and profile of its own
        self.builds += 1
        work = self.tmp / f'build{self.builds}'; logs = work / 'logs'; logs.mkdir(parents=True)
        patched = work / 'patched_v65536'; patched.with_name(patched.name + '.key').write_text(rewrite * 64 + '\n')
        shutil.rmtree(self.pdir, ignore_errors=True); self.derive(); g = game.Game(self.pdir)
        texts = iter([text] if isinstance(text, str) else text)
        clock = [0.0]
        def boot(host, patched, henv, rd, log, secs, done):
            self.boots += 1; log.write_text(next(texts) + '[dm] a line no check reads /private/path\n')
            if name == 'region': (logs / 'regions.tsv').write_text(table)
            done(); clock[0] += secs if rc is None else 0
            return rc
        with mock.patch.object(nsp, 'build_mac_host') as built, mock.patch.object(nsp, 'boot_mac', side_effect=boot), mock.patch.object(nsp.time, 'time', lambda: clock[0]):
            before = self.boots
            args = (REPO, self.ex, patched, work, self.env, logs, g)
            g = nsp.heap_check(*args) if name == 'heap' else nsp.region_check(*args)
        self.assertEqual(built.call_count, self.boots - before)   # no host is made for a boot that is not needed
        return g

    def records(self): return sorted((self.tmp / 'kept' / f'{TID:016X}' / 'checks').glob('*.json'))

    def test_another_engine_does_not_boot_the_same_game_again(self):
        first = self.check('region', NNMAIN + '[dm] [nvn] depth mode near=0 (as D3D / Metal)\n')
        again = self.check('region', '', rewrite='b')
        self.assertEqual(self.boots, 1)
        self.assertEqual((first.get('depth_mode'), again.get('depth_mode')), ('zero', 'zero'))
        stamp = lambda g: next(l for l in (g.dir / 'game.tsv').read_text().splitlines() if l.startswith('# address regions: '))
        self.assertTrue(stamp(again).endswith(f'(rewrite {"b" * 12})'))
        self.assertNotIn('/private/path', self.records()[0].read_text())

    def test_a_kept_table_is_judged_by_the_engine_that_reads_it(self):
        self.check('region', NNMAIN)
        with mock.patch.object(nsp.pg, 'stdalloc_cap_needed', return_value=0x60000000) as judge:
            g = self.check('region', '', rewrite='b')
        self.assertEqual((self.boots, g.get('stdalloc_cap')), (1, '0x60000000'))
        self.assertEqual(judge.call_args.args[0][0]['size'], 0x1000000)

    def test_a_cap_the_check_wrote_is_not_an_input(self):
        with mock.patch.object(nsp.pg, 'stdalloc_cap_needed', return_value=0x60000000):
            g = self.check('region', NNMAIN)
        log = self.tmp / 'kept.log'
        self.assertTrue(nsp.kept_boot('region', self.ex, self.tmp / 'build1/patched_v65536', {}, g, log).found)

    def test_heap_rounds_are_kept_one_by_one(self):
        texts = [NNMAIN + '[dm] SetHeapSize OOM: req 0xc9000000 > cap 0x8000000\n', NNMAIN + '[dm] [mem] heap 3.14 GB\n']
        first = self.check('heap', texts)
        again = self.check('heap', [])
        self.assertEqual((self.boots, len(self.records())), (2, 2))
        self.assertEqual((first.get('mem_alias'), again.get('mem_alias')), ('0x50000000', '0x50000000'))
        self.assertIn('# heap check: ', (again.dir / 'game.tsv').read_text())

    def test_other_game_code_boots(self):
        self.check('region', NNMAIN)
        nso(self.ex / 'ExeFS/main', 'ef' * 16); self.check('region', NNMAIN)
        self.assertEqual(self.boots, 2)
        nso(self.ex / 'ExeFS/main', BID2); self.check('region', '')
        self.assertEqual(self.boots, 2)

    def test_code_mods_count_by_content_not_by_folder(self):
        for n, (folder, data) in enumerate((('job1', b'a'), ('job2', b'a'), ('job3', b'b'))):
            (self.tmp / folder).mkdir(); (self.tmp / folder / 'x.ips').write_bytes(data)
            self.env = {'DM_EXEFS_PATCHES': str(self.tmp / folder)}
            self.check('region', NNMAIN)
            self.assertEqual(self.boots, (1, 1, 2)[n])

    def test_another_memory_layout_boots(self):
        self.check('region', NNMAIN)
        with (self.src / 'game.tsv').open('a') as f: f.write('sys_resource\t0x10000000\n')
        self.check('region', NNMAIN)
        self.assertEqual(self.boots, 2)

    def test_a_boot_that_ended_early_is_not_kept(self):
        self.check('region', NNMAIN, rc=1); self.check('region', '')
        self.assertEqual((self.boots, self.records()), (2, []))

    def test_a_damaged_record_boots_again(self):
        self.check('region', NNMAIN); self.records()[0].write_text('{')
        self.check('region', NNMAIN); self.check('region', '')
        self.assertEqual(self.boots, 2)

    def test_a_game_keeps_its_newest_records(self):
        with mock.patch.object(nsp.kept_boots, 'NEWEST', 2):
            for bid in ('01', '02', '03'): nso(self.ex / 'ExeFS/main', bid * 16); self.check('region', NNMAIN)
        self.assertEqual(len(self.records()), 2)


if __name__ == '__main__': unittest.main()

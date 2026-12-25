#!/usr/bin/env python3
# Shader library images compressed file by file (dm/tools/shader_pack.py), read back by the tool and by the host's C reader (dm/gfx/nvn/fork_shader_pack.h).
import json, os, random, subprocess, sys, tempfile, unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO / 'dm/tools'))
import shader_lib, shader_pack
from decomp import zstd_mod

try: zstd_mod()
except ImportError as e: raise unittest.SkipTest('no zstd module') from e

READER = r'''
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include "msl_image.h"
#define SHADER_PACK_LOG(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#include "fork_shader_pack.h"
// pack_read <image or pack> <out folder>: every file of the image into the folder, looked up by four threads at once and read through a map made before the first lookup
static romfs_img *m; static const char *out, *whole; static int failed;
static void *reader(void *unused) {
    (void)unused;
    for (uint64_t k = 1; k < m->n; k++) {
        char name[800]; snprintf(name, sizeof name, "%.*s", (int)m->e[k].nlen, m->names + m->e[k].name);
        const img_ent *x = msl_image_find(m, name);
        if (!x) { __atomic_store_n(&failed, 1, __ATOMIC_RELAXED); continue; }
        if (unused) continue;
        char path[2000]; snprintf(path, sizeof path, "%s/%s", out, name);
        FILE *f = fopen(path, "wb"); fwrite(whole + x->a, 1, x->b, f); fclose(f);
    }
    return NULL;
}
int main(int argc, char **argv) {
    (void)argc; m = romfs_image_open(argv[1]); out = argv[2];
    if (!m) { puts("refused"); return 1; }
    struct stat st; fstat(m->fd, &st);
    whole = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, m->fd, 0);
    pthread_t t[3];
    for (int i = 0; i < 3; i++) pthread_create(&t[i], NULL, reader, (void *)1);
    reader(NULL);
    for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
    if (msl_image_find(m, "not there")) failed = 1;
    munmap((void *)whole, (size_t)st.st_size); romfs_image_close(m);
    puts(failed ? "failed" : "read"); return failed;
}
'''


def shaders(chain, changed=0.0):
    r = random.Random(1); words = [r.randbytes(r.randint(8, 60)) for _ in range(900)]; out = {}
    for i in range(160):
        key = f'{r.getrandbits(64):016x}'; body = b''.join(r.choice(words) for _ in range(r.randint(20, 400)))
        if r.random() < changed: body = body[:90] + chain.encode() + body[102:]
        out[key + '_b.metallib'] = body
        out[key + '_b.json'] = b'{"key": "%s", "chain": "%s", "size": %d}' % (key.encode(), chain.encode(), len(body))
        if i % 9 == 0: out[key + '_bv.metallib'] = body
    out['inputs.tsv'] = b'game\t0100\n'; out['nothing.tsv'] = b''
    return out


class ShaderPack(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        t = tempfile.TemporaryDirectory(); cls.addClassCleanup(t.cleanup); cls.top = Path(t.name)
        (cls.top / 'read.c').write_text(READER)
        subprocess.run([os.environ.get('CC', 'cc'), '-O1', '-g', '-fsanitize=address,undefined', '-Wall', '-Wno-unused-function', '-I', REPO / 'dm/gfx/nvn', '-o', cls.top / 'read',
                        cls.top / 'read.c', REPO / 'dm/gfx/nvn/fork_zstd.c', '-lpthread'], check=True)

    def setUp(self):
        t = tempfile.TemporaryDirectory(); self.addCleanup(t.cleanup); self.root = Path(t.name); self.said = []

    def image(self, chain, files):
        path = self.root / f'b-{chain}.img'; seen = {}
        shader_lib.write(files, str(path), share={n: seen.setdefault(d, n) for n, d in files.items() if d})
        return path

    def pack(self, image, folder, *bases): return shader_pack.pack(image, self.root / folder, bases, self.said.append)

    def read(self, path):
        """What the host's reader gives: ('read', {name: bytes}), or ('refused' or 'failed', …) with its log in self.log"""
        out = Path(tempfile.mkdtemp(dir=self.root)); scratch = Path(tempfile.mkdtemp(dir=self.root))
        ran = subprocess.run([self.top / 'read', path, out], capture_output=True, text=True, env={**os.environ, 'TMPDIR': str(scratch)})
        self.log = ran.stderr; self.assertNotIn('Sanitizer', self.log); self.assertEqual(list(scratch.iterdir()), [], 'a scratch file was left behind')
        return ran.stdout.strip(), {p.name: p.read_bytes() for p in out.iterdir()}

    def test_a_plain_image_reads_as_before(self):
        files = shaders('a' * 12)
        self.assertEqual(self.read(self.image('a' * 12, files)), ('read', files))

    def test_a_pack_gives_back_its_files_and_its_image(self):
        files = shaders('a' * 12); image = self.image('a' * 12, files)
        made, = self.pack(image, 'one')
        self.assertLess(made.stat().st_size, image.stat().st_size / 2)
        self.assertEqual(self.read(made), ('read', files))
        shader_pack.Pack(made).unpack(self.root / 'back'); self.assertEqual((self.root / 'back').read_bytes(), image.read_bytes())

    def test_a_new_chain_is_a_small_pack_on_the_old_one(self):
        first, = self.pack(self.image('a' * 12, shaders('a' * 12)), 'one')
        files = shaders('b' * 12, 0.3); files['ffffffffffffffff_b.metallib'] = random.Random(5).randbytes(3000)
        made, base = self.pack(self.image('b' * 12, files), 'two', (first, None))
        self.assertEqual(base.read_bytes(), first.read_bytes()); self.assertLess(made.stat().st_size, base.stat().st_size / 4)
        self.assertEqual(self.read(made), ('read', files))

        later = shaders('c' * 12, 0.4); third, under = self.pack(self.image('c' * 12, later), 'three', (made, base))
        self.assertEqual(under.read_bytes(), first.read_bytes(), 'a pack on a pack takes the same base, never a chain')
        self.assertEqual(self.read(third), ('read', later))

    def test_the_same_image_takes_the_earlier_files(self):
        first, = self.pack(self.image('a' * 12, shaders('a' * 12)), 'one')
        second = self.image('b' * 12, shaders('b' * 12)); made = self.pack(second, 'two', (first, None))
        again = self.pack(second, 'three', (made[0], made[1]), (first, None))
        self.assertEqual([p.read_bytes() for p in again], [p.read_bytes() for p in made])

    def test_other_shaders_are_not_put_on_a_base(self):
        first, = self.pack(self.image('a' * 12, shaders('a' * 12)), 'one')
        other = {n[::-1] if n.endswith('.metallib') else n: d for n, d in shaders('b' * 12).items()}
        self.assertEqual(len(self.pack(self.image('b' * 12, other), 'two', (first, None))), 1)

    def test_a_missing_wrong_or_cut_base_is_refused(self):
        first, = self.pack(self.image('a' * 12, shaders('a' * 12)), 'one')
        made, base = self.pack(self.image('b' * 12, shaders('b' * 12, 0.3)), 'two', (first, None))
        good = base.read_bytes()
        wrong, = self.pack(self.image('d' * 12, shaders('d' * 12, 0.9)), 'four')
        for bad in (good[:-1], wrong.read_bytes(), made.read_bytes(), b''):
            base.write_bytes(bad); self.assertEqual(self.read(made)[0], 'refused'); self.assertIn('[RED]', self.log)
        base.unlink(); self.assertEqual(self.read(made)[0], 'refused')

    def test_it_tells_the_bytes_done_when_asked(self):
        image = self.image('a' * 12, shaders('a' * 12)); raw = self.image('b' * 12, shaders('b' * 12)); size = sum(shader_pack.Pack(self.pack(image, 'one')[0]).size)
        tool = [sys.executable, shader_pack.__file__, 'pack', image, self.root / 'two', '--base', raw, '--base', raw, '--base', image]
        run = lambda **env: subprocess.run(tool, check=True, capture_output=True, text=True, env={**os.environ, **env}).stdout.splitlines()
        lines = run(SHADER_PACK_PROGRESS='json'); told = [json.loads(x) for x in lines if x.startswith('{')]
        self.assertEqual([(x['step'], x['done'], x['total'], x['unit']) for x in told if x['done'] == x['total']], [(s, size, size, 'B') for s in ('compressing', 'checking')])
        said = [x for x in lines if not x.startswith('{')]
        self.assertEqual(said[0], '2 earlier libraries left out: not packed'); self.assertEqual(len(said), 2); self.assertEqual(run(SHADER_PACK_PROGRESS=''), said)

    def test_a_failed_check_names_the_first_bytes_that_differ(self):
        image = self.image('a' * 12, shaders('a' * 12)); made, = self.pack(image, 'one'); one = shader_pack.Pack(made)
        gap = next(a + n for a, n, b in zip(one.at, one.size, one.at[1:]) if b > a + n)
        data = bytearray(image.read_bytes()); self.assertEqual(data[gap], 0); data[gap] = 0x5A; image.write_bytes(data)
        with self.assertRaisesRegex(ValueError, f'at {gap} it holds 00.*, not 5a'): self.pack(image, 'two')
        self.assertEqual(list((self.root / 'two').iterdir()), [])

    def test_a_damaged_pack_never_crashes_the_reader(self):
        made, = self.pack(self.image('a' * 12, shaders('a' * 12)), 'one'); good = made.read_bytes(); r = random.Random(2)
        for _ in range(60):
            bad = bytearray(good); at = r.choice((r.randrange(104), r.randrange(len(bad)))); bad[at] ^= 1 << r.randrange(8)
            made.write_bytes(bad); self.assertIn(self.read(made)[0], ('refused', 'failed', 'read'))


if __name__ == '__main__': unittest.main()

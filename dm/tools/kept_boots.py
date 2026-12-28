"""What a boot of the NSP script showed (heap_check, region_check, the code plugins' starts), kept per game outside the build folder, so another build of the same game code does not start the game again.

A check's stamp lives in the profile and names the rewrite, so an engine update or a new build folder checks again, though the game asks for the same memory. Kept is what the boot showed (the host's log
lines the checks read and the region table), never the verdict: every build works its keys and its red lines out again with its own rules. A boot that ended early is not kept, since a later host may get
further. Raise FORMAT when a boot has to show something these records lack.

The code plugins' starts (Starts) are kept as the captures code_plugins.py reads, once it made a set of both: the comparison runs again in every build. What a start writes into code follows from the
modules and plugins as rewritten, the mods' files, the memory layout and the host files in EXL_HOST; those are the key, so an engine update that touches none of them starts nothing. At launch the
pages still go in only when they match what the start writes there."""
import base64, json, os, re, tempfile, time, zlib
from pathlib import Path

FORMAT = 1
FOLDER = '~/Library/Application Support/nxnative'   # <title ID>/checks/<check>-<key>.json, beside the game's last_build.json
NEWEST = 12                                         # records a game keeps of each check, by last use: a heap check takes up to three, the others one
READ = re.compile(r'SetHeapSize|\[mem\]|>>> nnMain|\[nvn\] depth mode')   # the log lines the checks look at (dm/games/profile_guess.py heap_signals, depth_signal)
LAYOUT = ('modules', 'op_mode', 'mem_reserve', 'mem_alias', 'mem_stack', 'app_pool', 'sys_resource')   # the profile's keys the boot's memory depends on

EXL_HOST = ('hle_exl.c', 'hle_exl_pages.c', 'hle_exl_pages.h', 'code_write.h', 'loader.c', 'hle_svc.c', 'hle_ro.c')   # dm/host: where modules sit, what a plugin finds in memory and which words it may write
SMALL = 1 << 20                                     # a mod's file up to this size counts by content, a larger one by size: a start reads settings and scripts, not textures


def record_file(check, key, g): return Path(os.path.expanduser(FOLDER)) / g.id / 'checks' / f'{check}-{key[:32]}.json' if FOLDER else None


def load(file):
    try: r = json.loads(file.read_text(encoding='utf-8')) if file else None
    except (OSError, ValueError): return None
    return r if isinstance(r, dict) and isinstance(r.get('date'), str) else None


def store(file, **record):   # best effort: a build never fails on it
    if not file: return
    try:
        file.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile('w', encoding='utf-8', dir=file.parent, prefix='.', suffix='.partial', delete=False) as f:
            json.dump({'date': time.strftime('%Y-%m-%d'), **record}, f)
        os.replace(f.name, file)
        check = file.name.partition('-')[0]
        for old in sorted(file.parent.glob(f'{check}-*.json'), key=lambda p: p.stat().st_mtime, reverse=True)[NEWEST:]: old.unlink()
    except OSError: pass


def used(file):
    try: os.utime(file)
    except OSError: pass


def game_code(exe_dir, patched, mods):
    """The inputs of a check boot that are the game's: its modules, the NROs it registers (by SHA-256, the second column of nro.tsv) and the files of its code
    mods (exefs_patch.folder_fingerprint_inputs), by content: a front end may lay the same mods out in a new folder for every build"""
    exe_dir, nros = Path(exe_dir), patched.with_name('nro_' + patched.name.removeprefix('patched_')) / 'nro.tsv'
    names = sorted(p.name for p in exe_dir.iterdir() if p.is_file() and not p.name.startswith('.'))
    rows = [l.split('\t')[:2] for l in nros.read_text(encoding='utf-8').splitlines() if l and not l.startswith('#')] if nros.is_file() else []
    return ('files', [exe_dir / n for n in names]), rows, ('files', mods)


class Boot:
    """One check boot: found when an earlier build kept it. run() gives its log (and table) back, or boots and keeps them once the check saw what it waits for"""

    def __init__(self, check, key, g, log, table=None):
        self.file = record_file(check, key, g)
        self.log, self.table = log, table
        self.record = self.read()
        self.found, self.date = self.record is not None, self.record['date'] if self.record else ''

    def read(self):
        r = load(self.file)
        return r if r and all(isinstance(r.get(k), str) for k in ('log', 'table')) else None

    def run(self, boot, done):
        """The host's exit code as boot() returns it; None (still running when the check had seen enough) for a kept one"""
        if self.file and self.record:
            self.log.parent.mkdir(parents=True, exist_ok=True)
            self.log.write_text(self.record['log'], encoding='utf-8')
            if self.table: self.table.write_text(self.record['table'], encoding='utf-8')
            used(self.file)
            return None
        rc = boot()
        if done(): self.keep()
        return rc

    def keep(self):
        try:
            lines = self.log.read_text(encoding='utf-8', errors='replace').splitlines(True)
            table = self.table.read_text(encoding='utf-8', errors='replace') if self.table and self.table.is_file() else ''
        except OSError: return
        store(self.file, log=''.join(l for l in lines if READ.search(l)), table=table)


def plugin_start(repo, patched, plugins, overlays):
    """The inputs of the code plugins' start: the game's modules as the app gets them, the rewritten plugins (their folders in load order), the mods' RomFS folders in their order and the host's part"""
    def rewritten(d): return ('files', sorted(p for x in ('patched.bin', 'fixups.tsv', 'changed.tsv') for p in d.glob(f'*.{x}') if not p.name.startswith('.')))
    def mod(root):
        small, rows = [], []
        for cur, dirs, names in os.walk(root):
            dirs[:] = sorted(n for n in dirs if not n.startswith('.'))
            for p in (Path(cur) / n for n in sorted(names) if not n.startswith('.')):
                size = p.stat().st_size; rows.append((p.relative_to(root).as_posix(), size))
                if size <= SMALL: small.append(p)
        return rows, ('files', small)
    return [rewritten(patched), *map(rewritten, plugins), *(x for o in overlays for x in mod(Path(o))), ('files', [repo / 'dm/host' / n for n in EXL_HOST])]


class Starts:
    """The captures of the code plugins' starts (DM_EXL_CAPTURE folders): found when an earlier build kept them"""

    def __init__(self, key, g):
        self.file = record_file('plugins', key, g)
        r = load(self.file)
        self.found, self.date = r.get('starts') if r else None, r['date'] if r else ''

    def restore(self, folder):
        """The kept captures as folders under folder; None when the record is damaged"""
        out = []
        try:
            for i, s in enumerate(self.found or ()):
                d = folder / f'kept{i + 1}'; d.mkdir(parents=True, exist_ok=True)
                (d / 'capture.tsv').write_text(s['table'], encoding='utf-8')
                (d / 'capture.bin').write_bytes(zlib.decompress(base64.b64decode(s['pages'], validate=True)))
                out.append(d)
        except (KeyError, TypeError, ValueError, zlib.error): return None
        used(self.file)
        return out

    def keep(self, captures):
        try: starts = [{'table': (c / 'capture.tsv').read_text(encoding='utf-8'), 'pages': base64.b64encode(zlib.compress((c / 'capture.bin').read_bytes())).decode()} for c in captures]
        except OSError: return
        store(self.file, starts=starts)

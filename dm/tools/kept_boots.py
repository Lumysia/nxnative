"""What a check boot of the NSP script showed (heap_check, region_check), kept per game outside the build folder, so another build of the same game code does not start the game again.

A check's stamp lives in the profile and names the rewrite, so an engine update or a new build folder checks again, though the game asks for the same memory. Kept is what the boot showed (the host's log
lines the checks read and the region table), never the verdict: every build works its keys and its red lines out again with its own rules. A boot that ended early is not kept, since a later host may get
further. Raise FORMAT when a boot has to show something these records lack."""
import json, os, re, tempfile, time
from pathlib import Path

FORMAT = 1
FOLDER = '~/Library/Application Support/nxnative'   # <title ID>/checks/<check>-<key>.json, beside the game's last_build.json
NEWEST = 12                                         # records a game keeps, by last use: a heap check takes up to three, a region check one
READ = re.compile(r'SetHeapSize|\[mem\]|>>> nnMain|\[nvn\] depth mode')   # the log lines the checks look at (dm/games/profile_guess.py heap_signals, depth_signal)
LAYOUT = ('modules', 'op_mode', 'mem_reserve', 'mem_alias', 'mem_stack', 'app_pool', 'sys_resource')   # the profile's keys the boot's memory depends on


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
        self.file = Path(os.path.expanduser(FOLDER)) / g.id / 'checks' / f'{check}-{key[:32]}.json' if FOLDER else None
        self.log, self.table = log, table
        self.record = self.read()
        self.found, self.date = self.record is not None, self.record['date'] if self.record else ''

    def read(self):
        try: r = json.loads(self.file.read_text(encoding='utf-8')) if self.file else None
        except (OSError, ValueError): return None
        return r if isinstance(r, dict) and all(isinstance(r.get(k), str) for k in ('date', 'log', 'table')) else None

    def run(self, boot, done):
        """The host's exit code as boot() returns it; None (still running when the check had seen enough) for a kept one"""
        if self.file and self.record:
            self.log.parent.mkdir(parents=True, exist_ok=True)
            self.log.write_text(self.record['log'], encoding='utf-8')
            if self.table: self.table.write_text(self.record['table'], encoding='utf-8')
            try: os.utime(self.file)
            except OSError: pass
            return None
        rc = boot()
        if done(): self.keep()
        return rc

    def keep(self):   # best effort: a build never fails on it
        if not self.file: return
        try:
            lines = self.log.read_text(encoding='utf-8', errors='replace').splitlines(True)
            table = self.table.read_text(encoding='utf-8', errors='replace') if self.table and self.table.is_file() else ''
            self.file.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile('w', encoding='utf-8', dir=self.file.parent, prefix='.', suffix='.partial', delete=False) as f:
                json.dump({'date': time.strftime('%Y-%m-%d'), 'log': ''.join(l for l in lines if READ.search(l)), 'table': table}, f)
            os.replace(f.name, self.file)
            for old in sorted(self.file.parent.glob('*.json'), key=lambda p: p.stat().st_mtime, reverse=True)[NEWEST:]: old.unlink()
        except OSError: pass

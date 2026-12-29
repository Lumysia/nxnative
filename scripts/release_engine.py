#!/usr/bin/env python3
"""Release a commit of main as the engine version Potoo's build hosts take (potoo/README.md).

  release_engine.py                    release the newest commit of main
  release_engine.py --commit <commit>  that commit of main instead
  --check                              check the pins and print engine.json, without a release

The version is named after the newest upstream release the commit contains, with `+potoo.N` counting ours on top of it. Before anything is published, every file the pins name is
downloaded and has to match its checksum. Exit code 0: released, or the commit already has a release. 1: a check or a command failed."""
import argparse
import concurrent.futures
import hashlib
import json
import re
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path

FORK = 'potoo-app/nxnative'
FORMAT = 1
TAG = 'engine-'
ROOT = Path(__file__).resolve().parent.parent
PINS = ROOT / 'potoo'


def run(*args):
    done = subprocess.run(args, cwd=ROOT, capture_output=True, text=True)
    if done.returncode: sys.exit(f'{" ".join(args[:4])}: {done.stderr.strip() or done.stdout.strip()}')
    return done.stdout.strip()


def commit_on_main(name):
    run('git', 'fetch', '-q', '--tags', 'https://github.com/seedds/nxnative.git', 'refs/tags/gui-v1.0.*:refs/tags/gui-v1.0.*')
    run('git', 'fetch', '-q', f'https://github.com/{FORK}.git', 'main')
    main = run('git', 'rev-parse', 'FETCH_HEAD')
    commit = run('git', 'rev-parse', '--verify', f'{name or main}^{{commit}}')
    run('git', 'merge-base', '--is-ancestor', commit, main)
    return commit


def releases():
    pages = json.loads(run('gh', 'api', '--paginate', '--slurp', f'repos/{FORK}/releases?per_page=100'))
    return {r['tag_name']: r['target_commitish'] for page in pages for r in page if r['tag_name'].startswith(TAG)}


def next_name(commit, made):
    upstream = run('git', 'describe', '--tags', '--abbrev=0', '--match', 'gui-v1.0.*', commit).removeprefix('gui-v')
    ours = [int(n) for tag in made if (n := tag.removeprefix(f'{TAG}{upstream}-potoo.')) != tag]
    return upstream, max(ours, default=0) + 1


def requirements():
    text = (PINS / 'requirements.txt').read_text().replace('\\\n', ' ')
    return [' '.join(line.split()) for line in text.splitlines() if line.strip() and not line.startswith('#')]


def package(name): return re.sub(r'[-_.]+', '-', name).lower()


def check_requirements(pinned):
    wanted = (PINS / 'requirements.in').read_text().split()
    if missing := [w for w in wanted if not any(package(w) == package(p.split()[0]) for p in pinned)]: sys.exit(f'requirements.txt lacks {", ".join(missing)}')
    if loose := [p.split()[0] for p in pinned if '--hash=sha256:' not in p]: sys.exit(f'no checksum for {", ".join(loose)}')
    named = re.search(r'pip install (lz4 .*)', (ROOT / 'README.md').read_text())
    if not named: sys.exit('README.md no longer has the line that installs the Python packages')
    ours = {package(w.split('==')[0]) for w in wanted}
    if new := {package(n) for n in re.findall(r'(?:^|\s)"?([A-Za-z][\w.]*)', re.sub(r';[^"]*', '', named[1]))} - ours: sys.exit(f'README.md installs what requirements.in lacks: {", ".join(sorted(new))}')


def check_download(download):
    seen = hashlib.sha256()
    try:
        with urllib.request.urlopen(download['url'], timeout=60) as file:
            while block := file.read(1 << 20): seen.update(block)
    except OSError as error: return f'{download["url"]}: {error}'
    return None if f'sha256:{seen.hexdigest()}' == download['sha256'] else f'{download["url"]}: another checksum'


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument('--commit')
    options.add_argument('--check', action='store_true')
    options = options.parse_args()
    commit, made = commit_on_main(options.commit), releases()
    if (tag := next((tag for tag, target in made.items() if target == commit), None)) and not options.check:
        print(f'{commit} is already released as {tag}')
        return
    upstream, number = next_name(commit, made)
    programs, packages = json.loads((PINS / 'programs.json').read_text()), requirements()
    check_requirements(packages)
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        wrong = pool.map(check_download, programs['packages'] + [r['download'] for r in programs['releases']] + [made_of['source']['download'] for made_of in programs['libraries']])
        if wrong := [w for w in wrong if w]: sys.exit('\n'.join(wrong))
    name = f'{upstream}+potoo.{number}'
    manifest = json.dumps({'format': FORMAT, 'version': {'name': name, 'commit': commit}, 'python': {'version': (PINS / 'python-version').read_text().strip(), 'packages': packages},
                           'programs': programs}, indent=2) + '\n'
    if options.check:
        print(manifest, end='')
        return
    with tempfile.TemporaryDirectory() as folder:
        file = Path(folder) / 'engine.json'
        file.write_text(manifest)
        notes = f'nxnative {upstream} with this fork\'s changes, as Potoo\'s build hosts use it. A build host installs it by itself; there is nothing to download by hand.'
        print(run('gh', 'release', 'create', f'{TAG}{upstream}-potoo.{number}', str(file), '-R', FORK, '--target', commit, '--title', f'Engine {name}', '--notes', notes, '--latest'))


if __name__ == '__main__': main()

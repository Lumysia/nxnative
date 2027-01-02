#!/usr/bin/env python3
"""Release a commit of main as the engine version Potoo's build hosts take (potoo/README.md).

  release_engine.py                    release the newest commit of main
  release_engine.py --commit <commit>  that commit of main instead
  --check                              check the pins and print engine.json, without a release
  --rehearse                           make the release as a draft nobody else sees, read it back and delete it

`shaders` in engine.json is the version of the shader chain: a build host takes a release with another one at most once a week, because every game then downloads its shaders again.

engine.json also says how much a build host downloads, so it can show how much is left: `bytes` beside each file, `python.sizes`, and `source` for the engine's own files as the host fetches them (`large` has the biggest by their Git
names, because an update gets only the files it lacks). --check leaves `source` out, since the commit may not be on GitHub yet.

With --check and --rehearse the commit need not be on main. The version is named after the newest upstream release the commit contains, with `+potoo.N` counting ours on top of it. Before anything is published, every file the pins name is
downloaded and has to match its checksum. Exit code 0: released, or the commit already has a release. 1: a check or a command failed."""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path

import take_upstream

FORK = 'potoo-app/nxnative'
FORMAT = 1
TAG = 'engine-'
MAC = 'macosx_26_0_arm64'
BATCH = 200
LARGE = 128 << 10
ROOT = Path(__file__).resolve().parent.parent
PINS = ROOT / 'potoo'


def run(*args):
    done = subprocess.run(args, cwd=ROOT, capture_output=True, text=True)
    if done.returncode: sys.exit(f'{" ".join(args[:4])}: {done.stderr.strip() or done.stdout.strip()}')
    return done.stdout.strip()


def commit_of(name, anywhere):
    run('git', 'fetch', '-q', '--tags', 'https://github.com/seedds/nxnative.git', 'refs/tags/gui-v1.0.*:refs/tags/gui-v1.0.*')
    run('git', 'fetch', '-q', f'https://github.com/{FORK}.git', 'main')
    main = run('git', 'rev-parse', 'FETCH_HEAD')
    commit = run('git', 'rev-parse', '--verify', f'{name or main}^{{commit}}')
    if not anywhere: run('git', 'merge-base', '--is-ancestor', commit, main)
    return commit


def releases():
    pages = json.loads(run('gh', 'api', '--paginate', '--slurp', f'repos/{FORK}/releases?per_page=100'))
    return {r['tag_name']: r['target_commitish'] for page in pages for r in page if r['tag_name'].startswith(TAG) and not r['draft']}


def next_name(commit, made):
    upstream = take_upstream.held_release(ROOT, commit).removeprefix('gui-v')
    ours = [int(n) for tag in made if (n := tag.removeprefix(f'{TAG}{upstream}-potoo.')) != tag]
    newest = max((tag.removeprefix(TAG).rpartition('-potoo.')[0] for tag in made), key=take_upstream.release_number, default=upstream)
    if take_upstream.release_number(newest) > take_upstream.release_number(upstream): sys.exit(f'{commit} holds upstream {upstream}, older than the released {newest}')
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
    """Writes its size into `download`; returns what is wrong with it."""
    seen, size = hashlib.sha256(), 0
    try:
        with urllib.request.urlopen(download['url'], timeout=60) as file:
            while block := file.read(1 << 20):
                seen.update(block)
                size += len(block)
    except OSError as error: return f'{download["url"]}: {error}'
    download['bytes'] = size
    return None if f'sha256:{seen.hexdigest()}' == download['sha256'] else f'{download["url"]}: another checksum'


def python_sizes(version, pinned):
    """The interpreter uv installs on a Mac, and each package as the file it takes there."""
    build = re.compile(rf'cpython-{re.escape(version)}\.\d+\+\d+-aarch64-apple-darwin-install_only_stripped\.tar\.gz')
    sizes = [a['size'] for a in json.loads(run('gh', 'api', 'repos/astral-sh/python-build-standalone/releases/latest'))['assets'] if build.fullmatch(a['name'])]
    if not sizes: sys.exit(f'no Python {version} for a Mac in python-build-standalone')
    with tempfile.TemporaryDirectory() as folder:
        pins = Path(folder) / 'requirements.txt'
        pins.write_text('\n'.join(pinned) + '\n')
        run(sys.executable, '-m', 'pip', 'download', '--quiet', '--no-deps', '--require-hashes', '--only-binary=:all:', '--implementation', 'cp', '--python-version', version, '--platform', MAC, '--dest', folder, '--requirement', str(pins))
        files = {package(f.name.split('-')[0]): f.stat().st_size for f in Path(folder).glob('*.whl')}
    return {'interpreter': sizes[0], 'packages': {name: files[package(name)] for name in (p.split('==')[0] for p in pinned)}}


def source_sizes(commit):
    """What the engine's files weigh in Git's packs, fetched the way Potoo's EngineRepository does: the commit without files or history, then its files in batches."""
    with tempfile.TemporaryDirectory() as clone:
        def git(*args, **options): return subprocess.run(['git', '-C', clone, *args], check=True, capture_output=True, text=True, env={**os.environ, 'GIT_NO_LAZY_FETCH': '1'}, **options).stdout
        for step in (['init', '-q'], ['remote', 'add', 'origin', f'https://github.com/{FORK}.git'], ['config', 'remote.origin.promisor', 'true'], ['config', 'remote.origin.partialclonefilter', 'blob:none']): git(*step)
        fetch = ['-c', 'fetch.negotiationAlgorithm=noop', 'fetch', '-q', '--no-tags', '--no-auto-maintenance', '--filter=blob:none', 'origin']
        git(*fetch, '--depth', '1', commit)
        names = [line[1:] for line in git('rev-list', '--objects', '--missing=print', f'{commit}^{{tree}}').splitlines() if line.startswith('?')]
        for start in range(0, len(names), BATCH): git(*fetch, *names[start:start + BATCH])
        sizes = dict(line.split() for line in git('cat-file', '--batch-check=%(objectname) %(objectsize:disk)', input='\n'.join(names)).splitlines())
    sizes = {name: int(size) for name, size in sizes.items()}
    return {'files': len(sizes), 'bytes': sum(sizes.values()), 'large': {name: size for name, size in sizes.items() if size >= LARGE}}


def shader_note(shaders, made):
    before = next(iter(made.values()), None)
    same = before and take_upstream.chain(ROOT, before) == shaders
    return f'Shader chain {shaders}, ' + ('the same as in the release before it.' if same else 'another one than in the release before it: every game gets a new shader library.')


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument('--commit')
    options.add_argument('--check', action='store_true')
    options.add_argument('--rehearse', action='store_true')
    options = options.parse_args()
    commit, made = commit_of(options.commit, options.check or options.rehearse), releases()
    if (tag := next((tag for tag, target in made.items() if target == commit), None)) and not (options.check or options.rehearse):
        print(f'{commit} is already released as {tag}')
        return
    upstream, number = next_name(commit, made)
    programs, packages = json.loads((PINS / 'programs.json').read_text()), requirements()
    check_requirements(packages)
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        wrong = pool.map(check_download, programs['packages'] + [r['download'] for r in programs['releases']] + [made_of['source']['download'] for made_of in programs['libraries']])
        if wrong := [w for w in wrong if w]: sys.exit('\n'.join(wrong))
    name, shaders = f'{upstream}+potoo.{number}', take_upstream.chain(ROOT, commit)
    version = (PINS / 'python-version').read_text().strip()
    engine = {'format': FORMAT, 'version': {'name': name, 'commit': commit}, 'shaders': shaders, 'python': {'version': version, 'packages': packages, 'sizes': python_sizes(version, packages)}, 'programs': programs}
    if not options.check: engine['source'] = source_sizes(commit)
    manifest = json.dumps(engine, indent=2) + '\n'
    if options.check:
        print(manifest, end='')
        return
    with tempfile.TemporaryDirectory() as folder:
        file = Path(folder) / 'engine.json'
        file.write_text(manifest)
        notes = f'nxnative {upstream} with this fork\'s changes, as Potoo\'s build hosts use it. A build host installs it by itself; there is nothing to download by hand.\n\n{shader_note(shaders, made)}'
        tag = f'{TAG}{upstream}-potoo.{number}'
        print(run('gh', 'release', 'create', tag, str(file), '-R', FORK, '--target', commit, '--title', f'Engine {name}', '--notes', notes, '--draft' if options.rehearse else '--latest'))
        if options.rehearse:
            back = Path(folder) / 'back'
            run('gh', 'release', 'download', tag, '-R', FORK, '-D', str(back))
            same = (back / file.name).read_text() == manifest
            run('gh', 'release', 'delete', tag, '-R', FORK, '--yes')
            if not same: sys.exit('the draft holds another engine.json')
            print(f'rehearsed: {tag} was a draft with shader chain {shaders} and is deleted')


if __name__ == '__main__': main()

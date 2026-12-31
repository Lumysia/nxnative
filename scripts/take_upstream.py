#!/usr/bin/env python3
"""Bring this fork onto upstream's newest gui-v1.0.* release: one merge commit, checked, in a pull request of its own (docs/decisions.md).

  take_upstream.py                    merge the newest release on a new branch in a worktree beside this one, check it, push it and open the pull request
  take_upstream.py --continue <dir>   the same from the check on, after conflicts were settled by hand in that worktree
  --tag <tag>                         that release instead of the newest
  --no-push                           stop before the push
  --branch-only                       push the merge as follow/<tag> and stop there: scripts/follow_upstream.py tests it and puts it on main

Exit code 0: main already has the release, or the pull request is open. 2: conflicts need a person; the worktree is left with them and every one is listed. 1: a check failed or a command did.
Files a tool writes are not merged but written again. The host tests, the sanitizers, the graphics tests and the iOS build run in the pull request's CI; on a Mac the host tests run here too.
The pull request is merged once its Mac and iOS builds are green, with `gh pr merge --merge`, never squashed: the release has to stay a parent, or the next merge meets every settled conflict again."""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

FORK = 'potoo-app/nxnative'
UPSTREAM = 'https://github.com/seedds/nxnative.git'
RELEASES = 'gui-v1.0.*'
FOLLOWING = 'follow/'
CHAIN_HEADER = 'dm/gfx/nvn/dmsh_chain.h'
UPSTREAMS_OWN = ('dm/tools/lint_c_baseline.tsv',)
UNION_THEN_WRITTEN = ('docs/env_switches.tsv',)
WRITTEN = {'dm/ios/Sources/player_env.h': 'dm/tools/env_switches.py', 'docs/env_switches.tsv': 'dm/tools/env_switches.py', 'docs/agents/symptoms.md': 'dm/tools/docs_symptoms.py',
           'docs/agents/game-patches.md': 'dm/tools/docs_patches.py', CHAIN_HEADER: 'dm/gfx/tools/dmsh_chain.py'}
WRITERS = (('dm/tools/env_switches.py',), ('dm/tools/docs_symptoms.py',), ('dm/tools/docs_patches.py',), ('dm/gfx/tools/dmsh_chain.py', '--header'))
OURS_TO_KEEP_IN_MIND = {'new threads or callbacks: do they stop when the session ends (dm_dormant, dm_end_on)?': r'pthread_create|dispatch_source_create|scheduledTimer|addObserverForName',
                        'new network code: does it go through a room\'s network (dm_net_vlan)?': r'\b(?:connect|sendto|recvfrom|sendmsg|getaddrinfo)\('}


def git(where, *args, check=True):
    done = subprocess.run(['git', '-C', str(where), *args], capture_output=True, text=True)
    if check and done.returncode: sys.exit(f'git {" ".join(args)}: {done.stderr.strip() or done.stdout.strip()}')
    return done.stdout.strip()


def git_ok(where, *args):
    return subprocess.run(['git', '-C', str(where), *args], capture_output=True).returncode == 0


def newest_release(repo):
    names = re.findall(r'refs/tags/(\S+)$', git(repo, 'ls-remote', '--tags', '--refs', UPSTREAM, RELEASES), re.M)
    return max(names, key=release_number)


def held_release(repo, commit):
    """The newest upstream release a commit holds. Upstream deletes tags of older releases, so the merges name it as well."""
    merges = re.findall(r'^merge: upstream (gui-v[\d.]+)', git(repo, 'log', '--format=%s', '--grep=^merge: upstream gui-v', commit), re.M)
    return max(merges + git(repo, 'tag', '--merged', commit, '--list', RELEASES).splitlines(), key=release_number)


def release_number(name): return [int(n) for n in re.findall(r'\d+', name)]


def conflicts(work):
    return git(work, 'diff', '--name-only', '--diff-filter=U').splitlines()


def settle_written_files(work):
    for path in conflicts(work):
        if path not in WRITTEN and path not in UPSTREAMS_OWN: continue
        if path in UNION_THEN_WRITTEN: (work / path).write_text(re.sub(r'^(?:<{7}|={7}|>{7}|\|{7}).*\n', '', (work / path).read_text(), flags=re.M))
        else: git(work, 'checkout', '--theirs', '--', path)
        git(work, 'add', '--', path)


def merge(repo, work, tag):
    git(repo, 'worktree', 'add', '-q', '-B', f'merge/{tag}', str(work), 'origin/main')
    merging = subprocess.run(['git', '-C', str(work), '-c', 'rerere.enabled=true', '-c', 'rerere.autoupdate=true', '-c', 'merge.conflictStyle=diff3', 'merge', '--no-ff', '--no-commit', tag], capture_output=True, text=True)
    if not git_ok(work, 'rev-parse', '-q', '--verify', 'MERGE_HEAD'): sys.exit(f'the merge of {tag} did not start in {work}: {(merging.stderr + merging.stdout)[-1500:]}')


def stop_for_a_person(work, left):
    print(f'{len(left)} files need a person, in {work}:')
    for path in left:
        text = (work / path).read_text(errors='replace') if (work / path).is_file() else ''
        print(f'  {path}: {len(re.findall("^<{7}", text, re.M)) or "deleted or renamed on one side"}')
    print(f'Settle and `git add` them (where upstream has the same feature, take upstream\'s), then: {Path(__file__).name} --continue {work}')
    sys.exit(2)


def write_files_again(work):
    for tool, *flags in WRITERS:
        done = subprocess.run([sys.executable, tool, *flags], cwd=work, capture_output=True, text=True)
        if done.returncode: sys.exit(f'{tool}: {done.stdout[-600:]}{done.stderr[-600:]}')


def commit(work, tag):
    git(work, 'add', '-u')
    if marked := git(work, 'diff', '--cached', '--check', '--diff-filter=AM', check=False):
        if leftover := re.findall(r'^.*leftover conflict marker.*$', marked, re.M): sys.exit('\n'.join(leftover))
    git(work, '-c', 'rerere.enabled=true', 'commit', '-q', '-m', f'merge: upstream {tag}')


def passes(tree, name):
    try: return not subprocess.run([sys.executable, '-m', 'unittest', f'dm/tools/tests/{name}'], cwd=tree, capture_output=True, timeout=900).returncode
    except subprocess.TimeoutExpired: return False


def fails_only_here(work, bare, name):
    if not (bare / 'dm/tools/tests' / name).is_file(): return not passes(work, name)
    return all(passes(bare, name) and not passes(work, name) for _ in range(3))


def tool_tests(repo, work, tag):
    failed = [p.name for p in sorted((work / 'dm/tools/tests').glob('test_*.py')) if not passes(work, p.name)]
    if not failed: return []
    bare = work.with_name(work.name + '-bare')
    git(repo, 'worktree', 'add', '-q', '--detach', str(bare), tag)
    try: return [name for name in failed if fails_only_here(work, bare, name)]
    finally: git(repo, 'worktree', 'remove', '--force', str(bare))


def host_tests(work):
    return subprocess.run('ulimit -n 4096; make -C dm/host/tests run', shell=True, cwd=work, stdout=subprocess.DEVNULL).returncode == 0


def chain(repo, commit_name):
    found = re.search(r'"([0-9a-f]{12})"', git(repo, 'show', f'{commit_name}:{CHAIN_HEADER}'))
    return found[1] if found else sys.exit(f'{commit_name}: no chain version in {CHAIN_HEADER}')


def footprint(repo, tag, commit_name):
    changed = git(repo, 'diff', '--shortstat', '--diff-filter=M', tag, commit_name)
    return changed or 'none'


def worth_a_look(repo, before, tag):
    base = git(repo, 'merge-base', before, tag)
    lines, path = {question: [] for question in OURS_TO_KEEP_IN_MIND}, ''
    for line in git(repo, 'diff', '-U0', base, tag, '--', 'dm/host/*.[chm]', 'dm/ios/Sources', ':!dm/host/tests').splitlines():
        if line.startswith('+++ b/'): path = line[6:]
        elif line.startswith('+'):
            for question, pattern in OURS_TO_KEEP_IN_MIND.items():
                if re.search(pattern, line): lines[question].append(f'`{path}`: `{line[1:].strip()[:110]}`')
    workflows = git(repo, 'diff', '--name-only', '-G', 'pull_request_target', base, tag, '--', '.github/workflows').splitlines()
    if workflows: lines['workflows on pull_request_target, which GitHub blocks on a public fork: disable them in the repository settings'] = [f'`{name}`' for name in workflows]
    return {question: found for question, found in lines.items() if found}


def report(repo, work, tag, regressions):
    before, after = git(work, 'rev-parse', 'HEAD^1'), git(work, 'rev-parse', 'HEAD')
    old, new = chain(repo, before), chain(work, after)
    same = new == chain(repo, tag)
    text = [f'Merges upstream `{tag}` ({git(work, "rev-list", "--count", f"{before}..{tag}")} commits). Merge it once the Mac and iOS builds are green, with a merge commit, never a squash.', '',
            f'- Shader chain: `{old}` to `{new}`, a new shader library for every game' if old != new else f'- Shader chain: still `{new}`, no game downloads its shaders again',
            *([] if same else ['- The chain differs from upstream\'s: a file it is made from has a change of ours']),
            f'- Upstream files this fork changes: {footprint(work, tag, after)}',
            '- Tool tests: ' + ('no failure that the release alone does not have' if not regressions else 'failing here and not in the release: ' + ', '.join(regressions))]
    for question, found in worth_a_look(repo, before, tag).items():
        text += ['', f'**{question[0].upper()}{question[1:]}**', '', *(f'- {line}' for line in found[:20]), *([f'- and {len(found) - 20} more'] if len(found) > 20 else [])]
    return '\n'.join(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--tag')
    ap.add_argument('--continue', dest='work', type=Path)
    ap.add_argument('--no-push', action='store_true')
    ap.add_argument('--branch-only', action='store_true')
    args = ap.parse_args()
    repo = Path(__file__).resolve().parents[1]
    if args.work:
        work = args.work.resolve()
        tag = git(work, 'branch', '--show-current').removeprefix('merge/')
    else:
        tag = args.tag or newest_release(repo)
        git(repo, 'fetch', '-q', 'origin', 'main')
        git(repo, 'fetch', '-q', UPSTREAM, f'refs/tags/{tag}:refs/tags/{tag}')
        if git_ok(repo, 'merge-base', '--is-ancestor', tag, 'origin/main'): return print(f'main has {tag}, the newest release')
        work = Path(git(repo, 'rev-parse', '--path-format=absolute', '--git-common-dir')).parent.with_name(f'nxnative-{tag}')
        merge(repo, work, tag)
    if git_ok(work, 'rev-parse', '-q', '--verify', 'MERGE_HEAD'):
        settle_written_files(work)
        if left := conflicts(work): stop_for_a_person(work, left)
        write_files_again(work)
        commit(work, tag)
    if args.no_push and args.branch_only: return print(f'not pushed: {work}')
    if args.branch_only: return git(work, 'push', '-q', '--force', 'origin', f'HEAD:refs/heads/{FOLLOWING}{tag}')
    regressions = tool_tests(repo, work, tag)
    host = sys.platform != 'darwin' or host_tests(work)
    text = report(repo, work, tag, regressions)
    print(text)
    if args.no_push: return print(f'not pushed: {work}')
    git(work, 'push', '-q', '-u', 'origin', f'merge/{tag}')
    subprocess.run(['gh', 'pr', 'create', '-R', FORK, '--base', 'main', '--head', f'merge/{tag}', '--title', f'merge: upstream {tag}', '--body', text], cwd=work, check=True, env=os.environ)
    if regressions or not host: sys.exit('the pull request is open, with failing tests to fix before it merges')


if __name__ == '__main__': main()

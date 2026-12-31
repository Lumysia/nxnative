#!/usr/bin/env python3
"""Follow upstream's releases: merge the newest one, build and test it, put it on main and release it for Potoo's build hosts (.github/workflows/engine.yml runs this).

  follow_upstream.py             do what is missing; with nothing newer upstream it does nothing
  follow_upstream.py --rehearse  go the same way for the newest release, whether main has it or not, but leave main alone: the release is a draft, read back and deleted
  --tag <tag>                    that upstream release instead of the newest

A conflict, a failing test or a pin that no longer holds opens one issue for that upstream release, and the last good engine stays the newest. An open issue keeps its release from being tried
again until main moves; a newer upstream release is tried by itself and takes the issue's place. Exit code 0: main and the releases are up to date, or an issue says why not. 1: something else went wrong, and
the next run tries again."""
import argparse
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

import release_engine
import take_upstream

FORK = take_upstream.FORK
UPSTREAM = 'seedds/nxnative'
TESTS = 'tests.yml'
NOT_THE_ENGINE = ('Coverage', 'macOS GUI')
BUILDS = ('Build check', 'Unsigned iOS app', 'Host unit tests')
ISSUE = re.compile(r'Upstream (gui-v\S+) is not in the engine')
REFUSED = re.compile(r'refusing to allow .* workflow')
TRIES = 8
ROOT = Path(__file__).resolve().parent.parent


class Stopped(Exception):
    """This upstream release needs a person."""


def run(*args):
    done = subprocess.run(args, cwd=ROOT, stdout=subprocess.PIPE, text=True)
    if done.returncode: sys.exit(f'{" ".join(map(str, args[:6]))}: exit code {done.returncode}')
    return done.stdout.strip()


def tool(*args):
    print(f'+ {" ".join(args)}', flush=True)
    return subprocess.run([sys.executable, *args], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def gh(*args): return run('gh', *args)


def api(path): return json.loads(gh('api', f'repos/{FORK}/{path}'))


def contains(commit, tag): return take_upstream.git_ok(ROOT, 'merge-base', '--is-ancestor', tag, commit)


def main_commit():
    run('git', 'fetch', '-q', 'origin', '+refs/heads/main:refs/remotes/origin/main')
    return run('git', 'rev-parse', 'origin/main')


def is_released(tag): return any(made.startswith(f'{release_engine.TAG}{tag.removeprefix("gui-v")}-potoo.') for made in release_engine.releases())


def open_issues():
    found = json.loads(gh('issue', 'list', '-R', FORK, '--state', 'open', '--limit', '200', '--json', 'number,title'))
    return {match[1]: issue['number'] for issue in found if (match := ISSUE.fullmatch(issue['title']))}


def pushed_by_hand(tag):
    """The merge of this release that somebody with the right to change workflows pushed for us, if it holds all of main."""
    branch = f'refs/heads/{take_upstream.FOLLOWING}{tag}'
    if not run('git', 'ls-remote', 'origin', branch): return None
    run('git', 'fetch', '-q', 'origin', branch)
    commit = run('git', 'rev-parse', 'FETCH_HEAD')
    return commit if contains(commit, tag) and contains(commit, main_commit()) else None


def left_waiting():
    """The newest release whose merge an earlier run left on its branch, for want of a runner. Upstream can be faster than the tests: what is nearly done is finished first."""
    start = f'refs/heads/{take_upstream.FOLLOWING}'
    tags = [line.split(start)[1] for line in run('git', 'ls-remote', 'origin', f'{start}*').splitlines()]
    return next((tag for tag in sorted(tags, reverse=True) if pushed_by_hand(tag)), None)


def needs_a_push(command):
    return Stopped(f'Needs a push by hand. It has no conflict, but changes a workflow, which GitHub lets only a person\'s login push. Run this in a clone, then start this workflow again:\n\n```\n{command}\n```')


def push(*what):
    """GitHub refuses the workflow's own token when the commits change a workflow, as some of upstream's do."""
    done = subprocess.run(['git', 'push', '-q', 'origin', *what], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if done.returncode and not REFUSED.search(done.stdout): sys.exit(f'git push {" ".join(what)}: {done.stdout.strip()}')
    return not done.returncode


def merged(tag):
    """The commit of a branch with this release on top of main."""
    if commit := pushed_by_hand(tag): return commit
    done = tool('scripts/take_upstream.py', '--tag', tag, '--branch-only')
    print(done.stdout, flush=True)
    if done.returncode == 2: raise Stopped(f'It conflicts with our changes.\n\n```\n{conflict_list(done.stdout)}\n```')
    if done.returncode and REFUSED.search(done.stdout): raise needs_a_push(f'scripts/take_upstream.py --tag {tag} --branch-only')
    if done.returncode: raise Stopped(f'`take_upstream.py` failed.\n\n```\n{done.stdout[-3000:]}\n```')
    return run('git', 'rev-parse', f'refs/heads/merge/{tag}')


def conflict_list(said): return '\n'.join(line for line in said.splitlines() if line.startswith('  '))


def unfinished(number):
    """The jobs of a run about the engine that did not pass; one the run skipped or never made did not either."""
    jobs = api(f'actions/runs/{number}/jobs?per_page=100')['jobs']
    missing: list[dict] = [{'name': name, 'conclusion': 'missing'} for name in BUILDS if not any(job['name'].startswith(name) for job in jobs)]
    return missing + [job for job in jobs if not job['name'].startswith(NOT_THE_ENGINE) and job['conclusion'] != 'success']


def broken(jobs): return [job for job in jobs if any(step['conclusion'] == 'failure' for step in job.get('steps', []))]


def tested(tree):
    runs = api(f'actions/workflows/{TESTS}/runs?status=success&per_page=100')['workflow_runs']
    return next((r['html_url'] for r in runs if r['head_commit']['tree_id'] == tree and not unfinished(r['id'])), None)


def test(commit, branch):
    """The run in which the Mac host, the iOS app and every test passed with this commit's files."""
    tree = run('git', 'rev-parse', f'{commit}^{{tree}}')
    if passed := tested(tree): return passed
    before = runs_of(commit)
    new = [r for r in before if r['status'] != 'completed']   # a push to main starts one by itself
    if not new and before and before[0]['conclusion'] in ('cancelled', 'failure') and not broken(unfinished(before[0]['id'])):
        gh('run', 'rerun', str(before[0]['id']), '-R', FORK, '--failed')   # it only lacked runners: what passed in it still counts
        time.sleep(60)
        new = before[:1]
    if not new: gh('workflow', 'run', TESTS, '-R', FORK, '--ref', branch)
    for _ in range(30):
        if new: break
        time.sleep(10)
        new = [r for r in runs_of(commit) if r['id'] not in {r['id'] for r in before}]
    else: sys.exit(f'{TESTS} did not start on {branch}')
    number, url = new[0]['id'], new[0]['html_url']
    print(f'tests: {url}', flush=True)
    fell = False
    for attempt in range(1, TRIES + 1):
        while api(f'actions/runs/{number}')['status'] != 'completed': time.sleep(60)
        failed = unfinished(number)
        if not failed: return url
        if passed := tested(tree): return passed   # another run of the same files was faster, and this one skipped them
        print(f'attempt {attempt}: ' + ', '.join(f'{job["name"]}: {job["conclusion"]}' for job in failed), flush=True)
        if (faults := broken(failed)) and fell: raise Stopped('It does not build or fails its tests: ' + ', '.join(f'[{job["name"]}]({job["html_url"]})' for job in faults))
        fell = fell or bool(faults)
        if attempt < TRIES:
            gh('run', 'rerun', str(number), '-R', FORK, '--failed')
            time.sleep(60)
    sys.exit(f'GitHub had no runner for {url}')


def runs_of(commit): return [r for r in api(f'actions/workflows/{TESTS}/runs?head_sha={commit}')['workflow_runs'] if r['event'] != 'pull_request']


def check_release(commit):
    done = tool('scripts/release_engine.py', '--check', '--commit', commit)
    if done.returncode: raise Stopped(f'Its release has a pin that no longer holds (`potoo/README.md`).\n\n```\n{done.stdout[-3000:]}\n```')


def put_on_main(commit, branch):
    tested = commit
    if not contains(commit, main_commit()):
        run('git', 'checkout', '-q', '--detach', 'origin/main')
        run('git', 'merge', '-q', '--no-ff', '-m', f'merge: {branch.removeprefix(take_upstream.FOLLOWING)} with what main got meanwhile', commit)
        commit = run('git', 'rev-parse', 'HEAD')
    if not push(f'{commit}:refs/heads/main'):
        raise needs_a_push(f'git push origin {commit}:refs/heads/main :{branch}' if commit == tested else f'scripts/take_upstream.py --tag {branch.removeprefix(take_upstream.FOLLOWING)} --branch-only')
    run('git', 'push', '-q', 'origin', '--delete', branch)
    return main_commit()


def release(commit, *options):
    done = tool('scripts/release_engine.py', '--commit', commit, *options)
    print(done.stdout, flush=True)
    if done.returncode: sys.exit('the release failed')


def was_tried(issue, commit): return f'main was {commit}' in gh('issue', 'view', str(issue), '-R', FORK, '--json', 'body')


def tell(tag, why, commit):
    where = f'{os.environ["GITHUB_SERVER_URL"]}/{FORK}/actions/runs/{os.environ["GITHUB_RUN_ID"]}' if 'GITHUB_RUN_ID' in os.environ else 'a run by hand'
    before = open_issues()
    body = f'{why}\n\nBuild hosts keep the last good engine. main was {commit}. Seen in {where}.\n\nTo settle it: `scripts/take_upstream.py --tag {tag}` (docs/decisions.md), then merge its pull request; the next run releases it. It is tried again when main moves or this issue is closed.'
    if tag in before: return gh('issue', 'edit', str(before[tag]), '-R', FORK, '--body', body)
    made = gh('issue', 'create', '-R', FORK, '--title', f'Upstream {tag} is not in the engine', '--body', body)
    print(made, flush=True)
    for number in before.values(): gh('issue', 'close', str(number), '-R', FORK, '--reason', 'not planned', '--comment', f'{made} is about a newer release.')


def settled(tag):
    for about, number in open_issues().items():
        if about <= tag: gh('issue', 'close', str(number), '-R', FORK, '--comment', f'{tag} is in the engine and released.')


def rehearse(tag):
    main = main_commit()
    if contains(main, tag): commit, branch = main, 'main'
    else: commit, branch = merged(tag), f'{take_upstream.FOLLOWING}{tag}'
    print(f'passed: {test(commit, branch)}', flush=True)
    check_release(commit)
    release(commit, '--rehearse')
    if branch != 'main': run('git', 'push', '-q', 'origin', '--delete', branch)


def release_main(tag):
    print(f'main has {tag}, which has no release yet', flush=True)
    commit = main_commit()
    test(commit, 'main')
    check_release(commit)
    release(commit)


def take(tag):
    commit, branch = merged(tag), f'{take_upstream.FOLLOWING}{tag}'
    try:
        test(commit, branch)
        check_release(commit)
    except Stopped:
        run('git', 'push', '-q', 'origin', '--delete', branch)
        raise
    release(put_on_main(commit, branch))


def attempt(step, tag):
    commit, issue = main_commit(), open_issues().get(tag)
    if issue and was_tried(issue, commit) and not (step is take and pushed_by_hand(tag)): return print(f'{tag} waits for its issue')
    try: step(tag)
    except Stopped as stopped: tell(tag, str(stopped), commit)
    else: settled(tag)


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument('--tag')
    options.add_argument('--rehearse', action='store_true')
    options = options.parse_args()
    newest = options.tag or json.loads(gh('release', 'view', '-R', UPSTREAM, '--json', 'tagName'))['tagName']
    run('git', 'fetch', '-q', '--force', take_upstream.UPSTREAM, 'refs/tags/gui-v1.0.*:refs/tags/gui-v1.0.*')
    print(f'upstream: {newest}', flush=True)
    if options.rehearse: return rehearse(newest)
    held = take_upstream.held_release(ROOT, main_commit())
    if not is_released(held): attempt(release_main, held)
    if not options.tag and (waiting := left_waiting()): attempt(take, waiting)
    if contains(main_commit(), newest): print(f'nothing newer: main has {newest}')
    else: attempt(take, newest)


if __name__ == '__main__': main()

"""scripts/follow_upstream.py: what counts as built, and which issue stands for which upstream release."""
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
import follow_upstream as follow


def job(name, conclusion, *steps): return {'name': name, 'conclusion': conclusion, 'html_url': f'https://example.com/{name}', 'steps': [{'conclusion': s} for s in steps]}


BUILT = [job(name, 'success') for name in follow.BUILDS]


class FakeGitHub:
    def __init__(self, attempts=()):
        self.attempts, self.issues, self.calls, self.started, self.said, self.passed, self.state = list(attempts), {}, [], False, '', False, 'queued'

    def api(self, path):
        if path.endswith('/jobs?per_page=100'): return {'jobs': self.attempts[0]}
        if path.startswith('actions/runs/'): return {'status': 'completed'}
        if 'status=success' in path and not self.passed: return {'workflow_runs': []}
        found = [{'id': 7, 'event': 'push', 'status': self.state, 'conclusion': 'cancelled', 'html_url': 'https://example.com/run', 'head_commit': {'tree_id': 'tree'}}]
        return {'workflow_runs': found if self.started else []}

    def gh(self, *args):
        self.calls.append(args[:2])
        if args[:2] == ('workflow', 'run'): self.started = True
        if args[:2] == ('run', 'rerun'): self.attempts.pop(0)
        if args[:2] == ('issue', 'view'): return self.said
        if '--body' in args: self.said = args[args.index('--body') + 1]
        if args[:2] == ('issue', 'create'):
            self.issues[args[args.index('--title') + 1]] = len(self.issues) + 1
            return 'https://example.com/issue'
        if args[:2] == ('issue', 'close'): self.issues = {title: n for title, n in self.issues.items() if str(n) != args[2]}
        if args[:2] == ('issue', 'list'): return follow.json.dumps([{'number': n, 'title': title} for title, n in self.issues.items()])
        return ''


class FollowTests(unittest.TestCase):
    def on(self, github):
        for name, fake in (('api', github.api), ('gh', github.gh), ('run', lambda *args: 'tree')):
            patch = mock.patch.object(follow, name, fake); patch.start(); self.addCleanup(patch.stop)
        patch = mock.patch.object(follow.time, 'sleep'); patch.start(); self.addCleanup(patch.stop)
        return github

    def test_what_is_not_the_engine_may_fail(self):
        self.on(FakeGitHub([[*BUILT, job('Coverage (host)', 'cancelled')]]))
        self.assertEqual(follow.test('commit', 'branch'), 'https://example.com/run')

    def test_a_run_that_skipped_the_build_proves_nothing(self):
        github = self.on(FakeGitHub([[job('Build check', 'skipped'), *BUILT[1:]]]))
        github.started = github.passed = True
        self.assertIsNone(follow.tested('tree'))

    def test_a_run_cancelled_before_it_had_jobs_proves_nothing(self):
        self.on(FakeGitHub([[]] * follow.TRIES))
        with self.assertRaises(SystemExit): follow.test('commit', 'branch')

    def test_a_job_without_a_runner_is_tried_again_and_is_nobodys_fault(self):
        lost = [job('Build check', 'cancelled'), *BUILT[1:]]
        self.on(FakeGitHub([lost, BUILT]))
        self.assertEqual(follow.test('commit', 'branch'), 'https://example.com/run')
        self.on(FakeGitHub([lost] * follow.TRIES))
        with self.assertRaises(SystemExit): follow.test('commit', 'branch')

    def test_a_run_that_is_already_there_is_waited_for(self):
        github = self.on(FakeGitHub([BUILT]))
        github.started = True
        self.assertEqual(follow.test('commit', 'main'), 'https://example.com/run')
        self.assertNotIn(('workflow', 'run'), github.calls)

    def test_a_run_that_only_lacked_a_runner_goes_on_where_it_stopped(self):
        github = self.on(FakeGitHub([[job('Build check', 'cancelled'), *BUILT[1:]], BUILT]))
        github.started, github.state = True, 'completed'
        self.assertEqual(follow.test('commit', 'branch'), 'https://example.com/run')
        self.assertEqual(github.calls, [('run', 'rerun')])

    def test_a_build_that_fails_twice_stops_the_release(self):
        github = self.on(FakeGitHub([[job('Build check', 'failure', 'success', 'failure'), *BUILT[1:]]] * 3))
        with self.assertRaises(follow.Stopped): follow.test('commit', 'branch')
        self.assertEqual(github.calls.count(('run', 'rerun')), 1)

    def test_an_attempt_without_a_runner_is_not_the_first_failure(self):
        lost, fell = ([job('Build check', *how), *BUILT[1:]] for how in (('cancelled',), ('failure', 'success', 'failure')))
        self.on(FakeGitHub([lost, fell, BUILT]))
        self.assertEqual(follow.test('commit', 'branch'), 'https://example.com/run')

    def test_the_held_release_is_known_after_upstream_deleted_its_tag(self):
        said = {'log': 'merge: upstream gui-v1.0.202612281123\nmerge: upstream gui-v1.0.202612250739', 'tag': 'gui-v1.0.202612251021'}
        with mock.patch.object(follow.take_upstream, 'git', lambda repo, command, *args: said[command]):
            self.assertEqual(follow.take_upstream.held_release('.', 'main'), 'gui-v1.0.202612281123')
            with self.assertRaises(SystemExit): follow.release_engine.next_name('main', {'engine-1.0.202612310139-potoo.1': 'later'})
            self.assertEqual(follow.release_engine.next_name('main', {'engine-1.0.202612281123-potoo.2': 'before'}), ('1.0.202612281123', 3))

    def test_a_refused_push_is_left_to_a_person_and_any_other_is_an_error(self):
        said = "! [remote rejected] main -> main (refusing to allow a GitHub App to create or update workflow `.github/workflows/tests.yml` without `workflows` permission)"
        with mock.patch.object(follow.subprocess, 'run', return_value=mock.Mock(returncode=1, stdout=said)): self.assertFalse(follow.push('main'))
        with mock.patch.object(follow.subprocess, 'run', return_value=mock.Mock(returncode=1, stdout='could not resolve host')), self.assertRaises(SystemExit): follow.push('main')

    def test_a_merge_pushed_by_hand_is_taken_though_its_issue_is_open(self):
        github = self.on(FakeGitHub())
        done = []
        def take(tag):
            if not done: raise follow.needs_a_push('git push')
        with mock.patch.object(follow, 'take', take), mock.patch.object(follow, 'pushed_by_hand', lambda tag: 'commit' if done else None):
            follow.attempt(take, 'gui-v1.0.1'); follow.attempt(take, 'gui-v1.0.1')
            self.assertEqual(len(github.issues), 1)
            done.append(True)
            follow.attempt(take, 'gui-v1.0.1')
        self.assertEqual(github.issues, {})

    def test_one_issue_for_a_release_and_only_the_newest_stays_open(self):
        github = self.on(FakeGitHub())
        def stops(tag): raise follow.Stopped('It conflicts.')
        for tag in ('gui-v1.0.1', 'gui-v1.0.1', 'gui-v1.0.2'): follow.attempt(stops, tag)
        self.assertEqual(list(github.issues), ['Upstream gui-v1.0.2 is not in the engine'])
        self.assertEqual(github.calls.count(('issue', 'create')), 2)
        follow.attempt(lambda tag: None, 'gui-v1.0.3')
        self.assertEqual(github.issues, {})

    def test_an_older_release_leaves_the_issue_of_a_newer_one_open(self):
        github = self.on(FakeGitHub())
        def stops(tag): raise follow.Stopped('It conflicts.')
        follow.attempt(stops, 'gui-v1.0.3')
        follow.attempt(lambda tag: None, 'gui-v1.0.2')
        self.assertEqual(list(github.issues), ['Upstream gui-v1.0.3 is not in the engine'])

    def test_the_newest_merge_that_still_holds_main_is_finished_first(self):
        branches = '\n'.join(f'commit\trefs/heads/follow/gui-v1.0.{n}' for n in (1, 2, 3))
        with mock.patch.object(follow, 'run', lambda *args: branches), mock.patch.object(follow, 'pushed_by_hand', lambda tag: tag != 'gui-v1.0.3'):
            self.assertEqual(follow.left_waiting(), 'gui-v1.0.2')

    def test_a_merge_settled_by_hand_is_released_though_its_issue_is_open(self):
        github = self.on(FakeGitHub())
        tried = []
        def stops(tag):
            tried.append(tag)
            raise follow.Stopped('A pin no longer holds.')
        for main in ('before', 'settled', 'settled'):
            with mock.patch.object(follow, 'main_commit', lambda main=main: main): follow.attempt(stops, 'gui-v1.0.1')
        self.assertEqual((len(tried), len(github.issues)), (2, 1))
        follow.attempt(lambda tag: None, 'gui-v1.0.1')
        self.assertEqual(github.issues, {})


if __name__ == '__main__':
    unittest.main()

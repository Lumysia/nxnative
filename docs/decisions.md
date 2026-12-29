# Decisions of this fork

What `potoo-app/nxnative` does differently from `seedds/nxnative` in how it is kept, and why. A decision stays until an entry below replaces it.

## Upstream releases come in as merge commits (2026-12-23)

`main` takes the newest upstream `gui-v1.0.*` tag as one merge commit per tag, in a pull request of its own merged with a merge commit (`gh pr merge --merge`). Such a pull request is never squashed, `main` is never rebased onto a tag, and nothing is force-pushed. Every other pull request is squashed into one commit.

- Front ends pin this repository by commit. A rebase drops the pinned commits off `main`; a merge keeps every one of them reachable.
- A squashed merge loses the tag as a parent, so the next merge would start from the old base and meet every settled conflict again.
- A rebase replays each of our commits, and a conflict can come back in each of them, every time.

The price is a history that is not one line. To read what this fork changes, compare the trees: `git diff <tag> main`.

Where upstream has the same feature as this fork, take upstream's and drop ours; keep our part only for what upstream does not do.

`scripts/take_upstream.py` does the mechanical part: it merges the newest release in a worktree, writes the generated files again, runs the tool tests against the bare release, and opens the pull request with what to look at. It stops and lists the files when conflicts need a person.

## This fork's code lives in its own files (2026-12-25)

A line of ours inside an upstream file is a conflict waiting for the next release. So upstream's files keep only the hook, and the code goes beside them:

- Host and graphics code: a `fork_<topic>.h` in the same folder, included by one line where the upstream file's statics are in scope. The folder stays flat, because the build scripts read it without its subfolders.
- A change to how a file reaches the outside (sockets, files, a clock): a header that wraps the calls, included after the others, as `fork_ldn_transport.h` does for `hle_ldn.c`. The upstream code below it stays as it is.
- Host tests: their own file and a rule in `dm/host/tests/fork.mk`. Tools: a module of their own that upstream's imports, as `dm/games/kept_boots.py` is for the packing script.
- Nothing the shader chain is made from (the list is in `dmsh_chain.py`): with a change there every game needs a new shader library, and the chain never equals upstream's.
- A fix upstream would want goes upstream, and leaves here once a release has it.

`git diff --shortstat --diff-filter=M <tag> main` is the measure.

## An upstream merge waits for the Mac and iOS builds, and the lint baseline is upstream's (2026-12-25)

The merge of `gui-v1.0.202612250739` had no conflict in `nvn_mtl.m` and did not compile: upstream had made three `pthread_mutex_t` an `os_unfair_lock`, which our session end still took as mutexes. So an upstream merge goes into `main` only after its Mac and iOS builds are green.

`dm/tools/lint_c_baseline.tsv` stays the file upstream has. When `lint-c` says after a merge that many findings are gone, look for a source that does not compile before running `--update`: the static analyzer skips such a source, and its findings only seem fixed.

## Potoo's build hosts take this engine from the releases here (2026-12-29)

A version written into Potoo goes stale with the app, and a build host nobody updates would start with an old engine. So every version Potoo should use is a release of this repository, tagged `engine-<upstream version>-potoo.N`, with an `engine.json` that names the commit and pins the Python packages, programs and libraries by checksum ([potoo/README.md](../potoo/README.md)). `scripts/release_engine.py` makes it, after an upstream merge is on `main` with its builds green.

- The commit never changes once it is released: games name the commit they were built with.
- The pins live here and not in Potoo, because a merge can need a new package or tool, and only this repository knows.
- `format` goes up only when an older Potoo could not read the file or build with the engine, as when the build script it calls changes; such a Potoo then takes the newest release it can read.

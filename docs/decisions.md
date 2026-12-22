# Decisions of this fork

What `Lumysia/nxnative` does differently from `seedds/nxnative` in how it is kept, and why. A decision stays until an entry below replaces it.

## Upstream releases come in as merge commits (2026-12-23)

`main` takes the newest upstream `gui-v1.0.*` tag as one merge commit per tag, in a pull request of its own merged with a merge commit (`gh pr merge --merge`). Such a pull request is never squashed, `main` is never rebased onto a tag, and nothing is force-pushed. Every other pull request is squashed into one commit.

- Front ends pin this repository by commit. A rebase drops the pinned commits off `main`; a merge keeps every one of them reachable.
- A squashed merge loses the tag as a parent, so the next merge would start from the old base and meet every settled conflict again.
- A rebase replays each of our commits, and a conflict can come back in each of them, every time.

The price is a history that is not one line. To read what this fork changes, compare the trees: `git diff <tag> main`.

Where upstream has the same feature as this fork, take upstream's and drop ours; keep our part only for what upstream does not do.

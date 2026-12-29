# What Potoo builds this engine with

A [Potoo](https://github.com/potoo-app/potoo) build host has no engine version of its own: it takes the newest release here whose tag starts with `engine-`, and reads what to install from the release's `engine.json`. `scripts/release_engine.py` writes that file from this folder.

| File | What it holds |
|---|---|
| `requirements.in` | The Python packages the tools import |
| `requirements.txt` | The same with everything they need, each pinned by checksum |
| `programs.json` | `packages`: programs and libraries from conda-forge. `releases`: programs that come as a release of their own. `libraries`: what the host compiles from source, because no published build has every part (VFS3 archives hold frames of zstd 0.4) |
| `python-version` | The Python the tools run with |

After a change to `requirements.in`:

```sh
uv pip compile --generate-hashes --python-version "$(cat potoo/python-version)" --python-platform aarch64-apple-darwin --no-header --no-annotate potoo/requirements.in -o potoo/requirements.txt
```

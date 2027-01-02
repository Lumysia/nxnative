# What Potoo builds this engine with

A [Potoo](https://github.com/potoo-app/potoo) build host has no engine version of its own: it takes the newest release here whose tag starts with `engine-`, and reads what to install from the release's `engine.json`. `scripts/release_engine.py` writes that file from this folder. Its `shaders` is the version of the shader chain: a release with the same one is taken at once, one with another at most once a week. It also holds what each part of a fresh install weighs, which the script measures, so a build host can say how much is left.

| File | What it holds |
|---|---|
| `requirements.in` | The Python packages the tools import |
| `requirements.txt` | The same with everything they need, each pinned by checksum |
| `programs.json` | `packages`: programs and libraries from conda-forge. `releases`: programs that come as a release of their own. `libraries`: what the host compiles from source, because no published build has every part (VFS3 archives hold frames of zstd 0.4) |
| `python-version` | The Python the tools run with |
| `calls.json` | What Potoo uses of this engine: the packing script's options, the other tools, the settings it starts games with. `dm/tools/tests/test_potoo_calls.py` fails when one is gone, so a merge that drops one is not released |

After a change to `requirements.in`:

```sh
uv pip compile --generate-hashes --python-version "$(cat potoo/python-version)" --python-platform aarch64-apple-darwin --no-header --no-annotate potoo/requirements.in -o potoo/requirements.txt
```

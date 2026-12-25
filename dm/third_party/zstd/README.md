Source: https://github.com/facebook/zstd, tag v1.6.0 (commit 916e8e70b33317d469a41ee837e47317807815c8). License in LICENSE (BSD 3-Clause). Unmodified.
`zstddeclib.c` is the decoder alone in one file, as `build/single_file_libs/create_single_file_decoder.sh` writes it; `zstd.h` and `zstd_errors.h` are its public headers from `lib/`.
Use: the host decompresses packed shader libraries with it (`dm/gfx/nvn/fork_shader_pack.h`, written by `dm/tools/shader_pack.py`). `dm/gfx/nvn/fork_zstd.c` compiles it.

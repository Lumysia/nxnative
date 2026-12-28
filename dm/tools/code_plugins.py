#!/usr/bin/env python3
"""Make the signed code pages of a game's code plugins from two captures of their start.

A capture (the Mac host with DM_EXL_CAPTURE=<dir>, dm/host/hle_exl_pages.c) holds every 16 KB code page the plugins'
start changed, with the modules in one span at a given address. Two captures at different addresses tell what a page
depends on:
  - words that are the same in both hold at any address (branches, PC-relative code)
  - 64-bit words that moved with the span are addresses in it (exlaunch's far hooks, callbacks and trampolines); the set
    then holds the pages for a few fixed addresses, and the app loads the modules at the first that is free
  - anything else (a heap address, a counter, a random value) cannot be signed ahead of time: the build stops there
The set is <out>/code_plugins.tsv and code_plugins.bin (the pages that hold at any address, then per base the others); gen_embed.py puts the pages into the app's signed code.

usage: code_plugins.py <capture A> <capture B> <out>
"""
import struct
import sys
from pathlib import Path
from typing import Any

PAGE = 0x4000
# Where a span can go in a 512 GB address space: the 64 GB above the GPU's range (0x1000000000 to 0x7000000000). Below that range iOS 27 keeps all but the first 6 GB for the shared cache, and
# above it malloc reserves two blocks of 12 GB at random places. Eight addresses 8 GB apart leave at least four free whatever malloc picks
BASES = tuple(range(0x7100000000, 0x8000000000, 0x200000000))
CAPTURE_BASES = (0x7100000000, 0x7110000000)   # where each capture starts to look for room, in steps of 8 GB: the low 32 bits differ


class PluginError(Exception):
    pass


def read_capture(folder):
    folder = Path(folder)
    path = folder / 'capture.tsv'
    if not path.is_file():
        raise PluginError(f'{path} is missing: the plugins\' start did not finish')
    lines = path.read_text().splitlines()
    if not lines or lines[0] != '# CODE_PLUGINS 1' or lines[-1] != 'end':
        raise PluginError(f'{path} is incomplete: the plugins\' start did not finish')
    cap: dict[str, Any] = {'modules': [], 'pages': [], 'refused': []}
    for line in lines[1:-1]:
        kind, *f = line.split('\t')
        if kind in ('base', 'len'):
            cap[kind] = int(f[0], 16)
        elif kind == 'module':
            cap['modules'].append((f[0], int(f[1], 16), int(f[2], 16), f[3], f[4]))
        elif kind in ('page', 'refused'):
            cap[kind if kind == 'refused' else 'pages'].append((f[0], int(f[1], 16)))
        else:
            raise PluginError(f'{path}: unknown row {kind}')
    data = (folder / 'capture.bin').read_bytes()
    if len(data) != len(cap['pages']) * PAGE:
        raise PluginError(f'{folder}/capture.bin does not hold the {len(cap["pages"])} pages of capture.tsv')
    cap['data'] = {p: data[i * PAGE:(i + 1) * PAGE] for i, p in enumerate(cap['pages'])}
    return cap


def page_addresses(where, a, b, cap_a, cap_b):
    """Offsets in the page of the 64-bit addresses in the span; PluginError at a word nothing explains."""
    out, i = [], 0
    while i < PAGE:
        if a[i:i + 4] == b[i:i + 4]:
            i += 4
            continue
        if i + 8 <= PAGE:
            qa, qb = struct.unpack_from('<Q', a, i)[0] - cap_a['base'], struct.unpack_from('<Q', b, i)[0] - cap_b['base']
            if qa == qb and 0 <= qa < cap_a['len']:
                out.append((i, qa))
                i += 8
                continue
        wa, wb = (struct.unpack_from('<I', x, i)[0] for x in (a, b))
        raise PluginError(f'{where[0]}+{where[1] + i:#x} is {wa:08x} at one start and {wb:08x} at the next: '
                          'a plugin whose code changes differ between starts cannot be signed into an app')
    return out


def make_set(folder_a, folder_b, out, bases=BASES):
    a, b = read_capture(folder_a), read_capture(folder_b)
    if (a['base'] ^ b['base']) & 0xFFFFFFFF == 0:
        raise PluginError('the two captures must differ in the low 32 bits of their address')
    if a['modules'] != b['modules'] or a['len'] != b['len']:
        raise PluginError('the two captures have different modules')
    if set(a['pages']) != set(b['pages']):
        name, off = sorted(set(a['pages']) ^ set(b['pages']))[0]
        raise PluginError(f'one start changes code at {name}+{off:#x} and the next does not: '
                          'a plugin whose code changes differ between starts cannot be signed into an app')
    pages = sorted(a['pages'], key=lambda p: ([m[0] for m in a['modules']].index(p[0]), p[1]))
    fixes = {p: page_addresses(p, a['data'][p], b['data'][p], a, b) for p in pages}
    fixed = [p for p in pages if fixes[p]]
    images = [a['data'][p] for p in pages if not fixes[p]]
    for base in (bases if fixed else ()):
        for p in fixed:
            page = bytearray(a['data'][p])
            for off, target in fixes[p]:
                struct.pack_into('<Q', page, off, base + target)
            images.append(bytes(page))
    rows = ['# CODE_PLUGINS 1'] + [f'base\t{b:x}' for b in bases] if fixed else ['# CODE_PLUGINS 1', 'base\tany']
    rows.append(f'len\t{a["len"]:x}')
    rows += [f'module\t{n}\t{off:x}\t{size:x}\t{build}\t{kind}' for n, off, size, build, kind in a['modules']]
    rows += [f'page\t{p[0]}\t{p[1]:x}\t{"base" if fixes[p] else "any"}' for p in pages]
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    (out / 'code_plugins.bin').write_bytes(b''.join(images))
    (out / 'code_plugins.tsv').write_text('\n'.join(rows) + '\n')
    return {'pages': len(pages), 'addresses': sum(map(len, fixes.values())), 'refused': a['refused'],
            'plugins': [m[0] for m in a['modules'] if m[4] == 'plugin']}


def main():
    if len(sys.argv) != 4:
        sys.exit((__doc__ or '').strip().splitlines()[-1])
    try:
        r = make_set(*sys.argv[1:])
    except PluginError as e:
        sys.exit(f'[RED] code plugins: {e}')
    print(f'code plugins {" ".join(r["plugins"])}: {r["pages"]} code pages, {r["addresses"]} addresses in them'
          + (f', {len(r["refused"])} words the rewriter owns left as they are' if r['refused'] else ''))


if __name__ == '__main__':
    main()

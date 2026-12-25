#!/usr/bin/env python3
# A game's shader library image (shader_lib.py) compressed file by file, for a build that is downloaded and kept on a device. The host reads it in place (dm/gfx/nvn/fork_shader_pack.h):
# a shader is decompressed when it is first loaded, so what a game never uses costs neither time nor memory. It gives back the image it was made from, byte for byte.
# Each distinct file of the image is one zstd frame, compressed against one of:
#   the dictionary      raw bytes of files spread over the image, kept in the pack: the shaders of one game share most of their code
#   a file of the base  an earlier pack of the same shaders. A new translation chain changes a few bytes of a shader, so the new library is a small pack beside the base, and a device
#                       that has the base downloads only that. A base is never itself on a base, so reading a shader takes two frames at most
# Layout, little endian: HEAD, the dictionary's frame, the table's frame, then the files' frames in table order.
# The table is the image's index followed by four columns with a value per distinct file, in the order of their offsets: offset (u64), size (u32), stored size (u32), reference (u32).
#   reference 0       the dictionary: the pack's own, or the base's when the pack has none
#   reference k + 1   file k of the base: the prefix of the frame, or the whole file when the stored size is 0
# Usage: shader_pack.py pack <image> <out folder> [--base PACK [ITS_BASE]]...   the pack as <out folder>/<image's name>, and what it needs beside it as <name without .img>.base. The bases are
#                                                                              tried in the order given; one that holds this very image is taken as it is
#        shader_pack.py unpack <pack> <image>                                   the image back
# SHADER_PACK_PROGRESS=json: the bytes done go to stdout as the progress lines of build_ipa_from_nsp.py --progress json, for a program that shows them
import argparse, array, concurrent.futures, hashlib, itertools, json, mmap, os, shutil, struct, sys, tempfile, time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import romfs
from decomp import zstd_mod

MAGIC = b'DMSHPAK1'
HEAD = struct.Struct('<8sQ32s32sIIIIII')   # magic, image size, image SHA-256, base's image SHA-256 (zeros without one), files, index size, table's frame, dictionary, dictionary's frame, 0
LEVEL, DICTIONARY = 19, 32 << 20
SHARED = 0.75    # of the image's bytes, in files the base has by name: under it a base is not worth trying
OVERLAY = 0.25   # of the base's size: a pack that grows past it is replaced by a whole one, the next base
COLUMNS = 'QIII'
WORKERS = os.cpu_count() or 4
PROGRESS = os.environ.get('SHADER_PACK_PROGRESS') == 'json'


def columns(raw, count):
    out, at = [], 0
    for code in COLUMNS:
        column = array.array(code); end = at + count * column.itemsize
        column.frombytes(raw[at:end]); out.append(column); at = end
    if at != len(raw): raise ValueError('shader pack table size')
    return out


def digest_of(view):
    h = hashlib.sha256()
    for at in range(0, len(view), 64 << 20): h.update(view[at:at + (64 << 20)])
    return h.digest()


def each(work, items):
    with concurrent.futures.ThreadPoolExecutor(WORKERS) as pool:
        items = iter(items); ahead = [pool.submit(work, x) for x in itertools.islice(items, WORKERS * 4)]
        while ahead:
            yield ahead.pop(0).result()
            ahead += [pool.submit(work, x) for x in itertools.islice(items, 1)]


def decompress(frame, size, prefix=None):
    zstd = zstd_mod()
    options = {int(zstd.DecompressionParameter.window_log_max): 27}
    out = zstd.decompress(frame, prefix, options) if prefix is not None else zstd.decompress(frame, options=options)
    if len(out) != size: raise ValueError(f'a shader pack frame holds {len(out)} bytes, not {size}')
    return out


def counted(step, sizes, results):
    """The results as they come, telling how many bytes of the step are done, at most twice a second"""
    total, done, begun = sum(sizes), 0, time.monotonic(); told = begun - 1
    for size, result in zip(sizes, results):
        done += size; now = time.monotonic()
        if PROGRESS and (done == total or now - told >= 0.5):
            told = now; eta = (now - begun) * (total - done) / done if now - begun > 2 else None
            print(json.dumps({'ev': 'progress', 'step': step, 'done': done, 'total': total, 'unit': 'B', 'eta': eta}), flush=True)
        yield result


class NotAPack(ValueError): pass


def raw_prefix(data): return zstd_mod().ZstdDict(data, is_raw=True)


class Pack:
    def __init__(self, path):
        self.path = Path(path)
        with open(path, 'rb') as f:
            head = f.read(HEAD.size)
            if len(head) != HEAD.size or head[:8] != MAGIC: raise NotAPack(f'not a shader pack: {path}')
            _, self.image_size, self.image, self.base, self.count, self.index_size, table, dictionary, dictionary_frame, _ = HEAD.unpack(head)
            self.dictionary = decompress(f.read(dictionary_frame), dictionary) if dictionary else b''
            raw = decompress(f.read(table), self.index_size + self.count * struct.calcsize('<' + COLUMNS))
            self.index = raw[:self.index_size]
            self.at, self.size, self.stored, self.reference = columns(raw[self.index_size:], self.count)
            self.frames = [f.tell(), *itertools.accumulate(self.stored, initial=f.tell())][1:]
        if self.frames[-1] != os.path.getsize(path): raise ValueError(f'incomplete shader pack: {path}')

    @property
    def needs_base(self): return self.base != bytes(32)

    def unpack(self, out, base=None):
        """The image into the file out, checked against its SHA-256. base: the base's image, as bytes or a map"""
        if self.needs_base and base is None: raise ValueError(f'{self.path} needs its base')
        based = Pack.table_of(base) if base is not None else []
        dictionary = self.dictionary or self.base_dictionary
        dictionary = raw_prefix(dictionary).as_digested_dict if dictionary else None
        with open(self.path, 'rb') as f, open(out, 'w+b') as image:
            index_at = self.image_size - self.index_size
            image.truncate(self.image_size)
            image.write(romfs.HEAD.pack(romfs.MAGIC, index_at, self.index_size, Pack.entries(self.index)))
            image.seek(index_at); image.write(self.index); image.flush()

            # One writer, and it writes the padding too: on a Mac short of memory, a few bytes no thread wrote, between files several threads were writing, can read back as something else than zero
            def one(k):
                reference, size = self.reference[k], self.size[k]
                prefix = dictionary
                if reference:
                    assert base is not None
                    at, length = based[reference - 1]; prefix = base[at:at + length]
                    if not self.stored[k]: return prefix
                    prefix = raw_prefix(prefix).as_prefix
                return decompress(os.pread(f.fileno(), self.stored[k], self.frames[k]), size, prefix)
            image.seek(romfs.HEAD.size)
            for at, data in zip(self.at, counted('checking', self.size, each(one, range(self.count)))):
                image.write(bytes(at - image.tell())); image.write(data)
            image.write(bytes(index_at - image.tell())); image.flush()
            with mmap.mmap(image.fileno(), 0, access=mmap.ACCESS_READ) as whole:
                if digest_of(memoryview(whole)) != self.image: raise ValueError(f'{self.path} does not give back its image')

    base_dictionary = b''

    @staticmethod
    def entries(index):   # an image's index starts with the root, whose children are every other entry (shader_lib.py)
        return romfs.ENT.unpack_from(index, 0)[1] + 1

    @staticmethod
    def names(index):
        """{name: (offset, size)} of a shader image's index"""
        count = Pack.entries(index); pool = count * romfs.ENT.size
        rows = (romfs.ENT.unpack_from(index, k * romfs.ENT.size) for k in range(1, count))
        return {index[pool + name:pool + name + length]: (at, size) for at, size, name, length, _, _ in rows}

    @staticmethod
    def table_of(image):
        return files_of(index_of(image))


def index_of(image):
    if image[:8] != romfs.MAGIC: raise ValueError('not a shader library image')
    _, at, size, _ = romfs.HEAD.unpack(image[:romfs.HEAD.size])
    return image[at:at + size]


def files_of(index): return sorted({x for x in Pack.names(index).values() if x[1]})


def dictionary_from(image, files):
    """Whole files at even steps over the image, up to DICTIONARY bytes; an image under four times that takes a quarter"""
    total = sum(size for _, size in files); room = min(DICTIONARY, total // 4)
    if not room: return b''
    step, seen, taken, out = total / room, 0, 0, []
    for at, size in files:
        seen += size
        if taken * step <= seen - size: out.append(image[at:at + size]); taken += size
    return b''.join(out)


def write(image, out, base=None):
    """image, as a map, into the pack out. base: (its Pack, its image as a map)"""
    zstd = zstd_mod()
    index = index_of(image); files = files_of(index)
    dictionary = b'' if base else dictionary_from(image, files)
    by_name, by_hash, based = {}, {}, []
    if base:
        root, old_image = base
        based = files_of(root.index); number = {x: k for k, x in enumerate(based)}
        old_names = Pack.names(root.index)
        for name, x in Pack.names(index).items():
            if x[1] and old_names.get(name, (0, 0))[1]: by_name.setdefault(x, number[old_names[name]])
        by_hash = {h: k for k, h in enumerate(each(lambda x: hashlib.sha256(old_image[x[0]:x[0] + x[1]]).digest(), based))}
    shared = dictionary or (base and root.dictionary)
    shared = raw_prefix(shared).as_digested_dict if shared else None

    def one(x):
        data = image[x[0]:x[0] + x[1]]
        same = by_hash.get(hashlib.sha256(data).digest()) if by_hash else None
        if same is not None: return b'', same + 1
        old = by_name.get(x)
        if old is not None:
            at, size = based[old]
            frame = zstd.compress(data, LEVEL, zstd_dict=raw_prefix(old_image[at:at + size]).as_prefix)
            if len(frame) * 4 < len(data): return frame, old + 1
            whole = zstd.compress(data, LEVEL, zstd_dict=shared)
            return (frame, old + 1) if len(frame) <= len(whole) else (whole, 0)
        return zstd.compress(data, LEVEL, zstd_dict=shared), 0

    with open(out, 'wb') as f, tempfile.TemporaryFile(dir=os.path.dirname(out)) as body:
        stored, reference = array.array('I'), array.array('I')
        for frame, k in counted('compressing', [size for _, size in files], each(one, files)): body.write(frame); stored.append(len(frame)); reference.append(k)
        table = index + array.array('Q', (at for at, _ in files)).tobytes() + array.array('I', (size for _, size in files)).tobytes() + stored.tobytes() + reference.tobytes()
        table_frame = zstd.compress(table, LEVEL)
        dictionary_frame = zstd.compress(dictionary, options={zstd.CompressionParameter.compression_level: LEVEL, zstd.CompressionParameter.window_log: 25}) if dictionary else b''
        f.write(HEAD.pack(MAGIC, len(image), digest_of(memoryview(image)), root.image if base else bytes(32), len(files), len(index), len(table_frame), len(dictionary), len(dictionary_frame), 0))
        f.write(dictionary_frame); f.write(table_frame)
        body.seek(0); shutil.copyfileobj(body, f, 8 << 20)


class Mapped:
    def __init__(self, path): self.path = path
    def __enter__(self):
        self.file = open(self.path, 'rb'); self.map = mmap.mmap(self.file.fileno(), 0, access=mmap.ACCESS_READ)
        return self.map
    def __exit__(self, *_): self.map.close(); self.file.close()


def clone(source, target):
    shutil.copyfile(source, target)


def shares(image, pack):
    names, old = Pack.names(index_of(image)), Pack.names(pack.index)
    return sum(size for name, (_, size) in names.items() if name in old) >= SHARED * sum(size for _, size in names.values())


def check(made, image, out, base=None):
    """Refuses a pack that does not give back the image it was made from, and says where they first differ"""
    try: made.unpack(out, base)
    except ValueError as e:
        if not os.path.exists(out) or os.path.getsize(out) != len(image): raise
        with Mapped(out) as back:
            step = 1 << 20
            for at in range(0, len(image), step):
                was, now = image[at:at + step], back[at:at + step]
                if was == now: continue
                k = next(k for k in range(len(was)) if was[k] != now[k])
                raise ValueError(f'{e}: at {at + k} it holds {now[k:k + 16].hex()}, not {was[k:k + 16].hex()}') from e
        raise


def pack(image, folder, bases, say=print):
    """image into folder, as the file of its name, with the base it needs beside it. bases: (pack, its base or None) paths, the preferred first. Returns the files written"""
    image, folder = Path(image), Path(folder); target = folder / image.name; beside = target.with_suffix('.base')
    folder.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder, prefix='.pack-') as work, Mapped(image) as data:
        digest = digest_of(memoryview(data)); work = Path(work); made = work / 'made'
        tried, unpacked = set(), set()
        for path, under in bases:
            try: old = Pack(path)
            except NotAPack: unpacked.add(path); continue
            except (OSError, ValueError) as e: say(f'base left out: {e}'); continue
            if old.image == digest:
                say(f'{image.name}: the same image as an earlier build')
                clone(path, target)
                if old.needs_base: clone(under, beside); return [target, beside]
                return [target]
            root = Path(under) if old.needs_base else Path(path)
            if root in tried: continue
            tried.add(root)
            whole = Pack(root)
            if whole.needs_base or not shares(data, whole): continue
            whole.unpack(work / 'base')
            with Mapped(work / 'base') as based: write(data, made, (whole, based))
            if made.stat().st_size > OVERLAY * root.stat().st_size: say(f'{image.name}: too far from its base'); continue
            new = Pack(made); new.base_dictionary = whole.dictionary
            with Mapped(work / 'base') as based: check(new, data, work / 'check', based)
            clone(root, beside); os.replace(made, target)
            say(f'{image.name}: {image.stat().st_size} bytes as {target.stat().st_size}, on a base of {beside.stat().st_size}')
            return [target, beside]
        if unpacked: say(f'{len(unpacked)} earlier librar{"y" if len(unpacked) == 1 else "ies"} left out: not packed')
        write(data, made); check(Pack(made), data, work / 'check'); os.replace(made, target)
        say(f'{image.name}: {image.stat().st_size} bytes as {target.stat().st_size}')
        return [target]


def main():
    ap = argparse.ArgumentParser(description='A shader library image compressed file by file')
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('pack'); p.add_argument('image'); p.add_argument('folder'); p.add_argument('--base', nargs='+', action='append', default=[], metavar=('PACK', 'ITS_BASE'))
    u = sub.add_parser('unpack'); u.add_argument('pack'); u.add_argument('image'); u.add_argument('--base')
    a = ap.parse_args()
    try:
        if a.cmd == 'pack': pack(a.image, a.folder, [(b[0], b[1] if len(b) > 1 else None) for b in a.base]); return 0
        new = Pack(a.pack)
        if not new.needs_base: new.unpack(a.image); return 0
        base = Pack(a.base or Path(a.pack).with_suffix('.base'))
        if base.image != new.base: raise ValueError(f'{base.path} is not the base of {a.pack}')
        new.base_dictionary = base.dictionary
        with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(a.image))) as work:
            base.unpack(Path(work) / 'base')
            with Mapped(Path(work) / 'base') as based: new.unpack(a.image, based)
    except (OSError, ValueError) as e: sys.exit(f'[RED] {e}')
    return 0


if __name__ == '__main__': sys.exit(main())

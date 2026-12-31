"""Why a stage of the packing script is built again: the inputs behind each of its keys, kept beside the key file and compared when the key changes."""
import hashlib
import json

FILES_LISTED = 200   # a 'files' input of more files than this is recorded as one part, not one per file (a shader package's 54,262 files would fill the record)
INPUTS_KEPT = 3   # the inputs of this many recent keys stay beside a stage's key file, so a key that changes can say what changed
INPUT_PARTS = {}   # key -> [(label, digest)] of every fingerprint made by this run, for reused() to record and compare


class Recorder:
    """A sha256 that also keeps a digest of each input: starts() names the input whose updates follow."""
    def __init__(self):
        self.whole, self.parts, self.item = hashlib.sha256(), [], ('', None, hashlib.sha256(), [])

    def starts(self, kind, v):
        self.ends()
        self.item = (kind, v, hashlib.sha256(), [])

    def update(self, data):
        self.whole.update(data)
        kind, _, digest, seen = self.item
        digest.update(data)
        if kind == 'files': seen.append(data)

    def ends(self):
        kind, v, digest, seen = self.item
        if not kind: return
        self.item = ('', None, hashlib.sha256(), [])
        if kind == 'files' and len(seen) // 2 <= FILES_LISTED:
            self.parts += [(f'file {name[:-1].decode()}', 'missing' if content == b'missing' else content.hex()[:12]) for name, content in zip(seen[1::2], seen[2::2])]
            return
        label = (f'{len(seen) // 2} files from {seen[1][:-1].decode()}' if kind == 'files' else f'{kind} {str(v).rstrip("/").rpartition("/")[2]}' if kind in ('tree', 'stat')
                 else f'{kind} {str(v[0]).rpartition("/")[2]}' if kind in ('cmd', 'tool') else f'value {repr(v)[:50]}')
        self.parts.append((label, digest.hexdigest()[:12]))

    def hexdigest(self):
        self.ends()
        key = self.whole.hexdigest()
        INPUT_PARTS[key] = self.parts
        return key


def reused(keyfile, key, say):   # the note the stage's last successful run wrote beside its key ('' when none), or None when the key differs or is missing; a key that differs from a recorded earlier one says which inputs changed
    try: k, _, note = keyfile.read_text().partition('\n')
    except OSError: k, note = None, ''
    if (parts := INPUT_PARTS.get(key)) is not None:
        sidecar = keyfile.with_name(keyfile.name + '.inputs')
        try: record = json.loads(sidecar.read_text())
        except (OSError, ValueError): record = {}
        if k is not None and k != key: say(why_not_reused(keyfile, record.get(k), parts))
        record = {x: record[x] for x in list(record)[-(INPUTS_KEPT - 1):] if x != key} | {key: parts}
        try: sidecar.write_text(json.dumps(record))
        except OSError: pass
    return note.strip() if k == key else None


def why_not_reused(keyfile, before, now):   # the line a stage's changed key gets: what differs from the inputs recorded for the key it had, or that none were recorded
    if before is None: return f'[NOTE] {keyfile.name}: built again, its inputs changed since the last build (no input list was recorded then, so which is not known)'
    old, new = dict(map(tuple, before)), dict(map(tuple, now))
    changed = [f'{n} ({"added" if n not in old else "changed"})' for n in new if old.get(n) != new[n]] + [f'{n} (gone)' for n in old if n not in new]
    shown = ', '.join(changed[:6]) + (f' and {len(changed) - 6} more' if len(changed) > 6 else '')
    return f'[NOTE] {keyfile.name}: built again, inputs changed: {shown or "the order of its inputs"}'

#!/usr/bin/env python3
"""Whether everything of a game is in its packed copy and can be read: checkcopy.py GAME COPY [--reader PROGRAM]

Every file of GAME that packing does not leave out on purpose has to be in COPY. Data, scripts, fonts and kept sounds must
be the same bytes; pictures must decode at the same size. --reader is tests/packer/reader.cpp built for the PC: it reads
all of them once more, through the file layer the Vita's MV/MZ runtime has. testcopy.py runs this for each copy it makes."""
import argparse, collections, ctypes as C, json, os, subprocess, sys, tempfile
from pathlib import Path
import hrpack
from hrpack import Game, Packer, mv_open


def size_of(data):
    w, h, p = C.c_int32(), C.c_int32(), C.c_void_p()
    if not hrpack.lib().hp_decode(data, C.c_uint64(len(data)), C.byref(w), C.byref(h), C.byref(p)):
        return None
    hrpack.lib().hp_free(p)
    return w.value, h.value


def check(packer, copy, changed=(), reader=None):
    """Stops the program with the first problems, or returns how many files of each kind were read."""
    g, bad, seen = packer.g, [], collections.Counter()
    files, archives, _ = packer.sources()
    home = copy / g.prefix
    rows, load = hrpack.container_read(home) if (home / 'hardrpg.pak').exists() else ({}, None)
    packed = {a[0]: {m[0]: m for m in hrpack.rgss_members(copy / a[0])[1]} for a in archives}
    changed, listed = set(changed), []
    with tempfile.TemporaryDirectory(prefix='checkcopy-', dir=os.environ.get('TMPDIR')) as t:
        for f in files:
            rel, _, inside = f
            local = rel[len(g.prefix):] if rel.startswith(g.prefix) else None
            try:
                if inside:
                    m = packed[inside[0]][inside[1]]
                    with (copy / inside[0]).open('rb') as h:
                        h.seek(m[1])
                        now = hrpack.rgss_crypt(h.read(m[2]), m[3])
                elif (copy / rel).is_file():
                    now = (copy / rel).read_bytes()
                else:
                    now = load(rows[hrpack.fnv(local)])
            except Exception as e:   # also zstandard's own errors
                bad.append(f'{rel}: missing or damaged ({type(e).__name__})')
                continue
            was = packer.read(f)
            if local in changed:
                seen['blank, silent or black on purpose'] += 1
            elif now == was:
                seen['same bytes'] += 1
            elif Path(rel).suffix.lower() in hrpack.PICTURES:
                a, b = (size_of(mv_open(d, g.key)[0]) for d in (was, now))
                seen['pictures, packed'] += 1
                if not a or a != b:
                    bad.append(f'{rel}: {a} became {b}')
            elif packer.a.sound in ('balanced', 'small') and Path(rel).suffix.lower() in hrpack.SOUNDS:
                seen['sounds, smaller'] += 1
            elif packer.is_minifiable_json(rel) and now == hrpack.minify_json(was):
                seen['minified JSON'] += 1
            elif Path(rel).suffix.lower() == '.ttf' and now == hrpack.optimize_font(was, strip_hinting=bool(g.www)):
                seen['trimmed font'] += 1
            else:
                bad.append(f'{rel}: other contents')
            if reader and local and not inside and now and '\t' not in local:
                p = Path(t, str(len(listed)))
                p.write_bytes(now)
                listed.append(f'{local}\t{p}\t{len(was)}\n')
        if listed:
            Path(t, 'list').write_text(''.join(listed))
            r = subprocess.run([reader, home, 'files', Path(t, 'list')], capture_output=True, text=True)
            if r.returncode:
                bad.append("the runtime's file layer: " + (r.stderr or r.stdout)[-400:])
            else:
                seen["also read by the runtime's file layer"] = len(listed)
    if bad:
        sys.exit(f'{len(bad)} files are not right in {copy}: {bad[:5]}')
    return dict(seen)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('game', type=Path)
    ap.add_argument('copy', type=Path)
    ap.add_argument('--reader', default=os.environ.get('HRPACK_READER'))
    a = ap.parse_args()
    a.full_size, a.pictures = False, 'lossless'
    g = Game(a.game.absolute())
    report = json.loads((a.copy.absolute() / g.prefix / 'hardrpg-packed.json').read_text('utf-8'))
    if 'test_copy' in report:
        sys.exit('testcopy.py checks its copies itself')
    a.sound = report['settings']['sound']
    print(check(Packer(g, a), a.copy.absolute(), reader=a.reader))


if __name__ == '__main__':
    main()

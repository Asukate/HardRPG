#!/usr/bin/env python3
"""Compares two packed copies of one game, such as the PC tool's and the page's: compare.py ONE OTHER
The same files must be in both. Pictures are compared as decoded pixels, everything else byte for byte."""
import collections, ctypes as C, math, os, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/packer'))
import hrpack as H

def contents(root):
    """{name: loader} of every file, also those in the container and in RGSS archives."""
    out = {}
    paks = list(root.rglob('hardrpg.pak'))
    names = {}
    if paks:
        home = paks[0].parent
        rows, load = H.container_read(home)
        out.update({('pak', h): (lambda r=r: load(r)) for h, r in rows.items()})
    for p in root.rglob('*'):
        rel = p.relative_to(root).as_posix()
        if not p.is_file() or p.name.startswith('hardrpg.p') or p.name == 'hardrpg-packed.json':
            continue
        if p.suffix.lower() in ('.rgssad', '.rgss2a', '.rgss3a'):
            version, members = H.rgss_members(p)
            def one(m, p=p):
                with p.open('rb') as f:
                    f.seek(m[1]); return H.rgss_crypt(f.read(m[2]), m[3])
            out[rel, 'version'] = lambda v=version: bytes([v])
            for i, m in enumerate(members):
                out[rel, i, m[0]] = lambda m=m: one(m)
        else:
            out[rel] = p.read_bytes
    return out
def pixels(data, key):
    inner, _ = H.mv_open(data, key)
    w, h, q = C.c_int32(), C.c_int32(), C.c_void_p()
    if inner[:4] not in (b'RIFF', b'HPIC', b'\x89PNG'[:4], b'\xff\xd8\xff\xe0') or not H.lib().hp_decode(inner, C.c_uint64(len(inner)), C.byref(w), C.byref(h), C.byref(q)):
        return None
    r = C.string_at(q.value, w.value * h.value * 4); H.lib().hp_free(q); return w.value, h.value, r

one, two = Path(sys.argv[1]), Path(sys.argv[2])
a, b = contents(one), contents(two)
www = next((p.parents[1] for p in one.rglob('data/System.json')), None)
key = H.mv_key(www) if www else None
if a.keys() != b.keys():
    sys.exit(f'different files: only in the first {list(a.keys() - b.keys())[:5]}, only in the second {list(b.keys() - a.keys())[:5]}')
count, worst, bad = collections.Counter(), 99, []
sound = [0, 0]
for n in a:
    x, y = a[n](), b[n]()
    if x == y:
        count['same bytes'] += 1; continue
    p, q = pixels(x, key), pixels(y, key)
    if p and q and p[:2] == q[:2]:
        if p[2] == q[2]:
            count['same pixels'] += 1
        else:
            import numpy as np
            i, j = (np.frombuffer(v[2], np.uint8).reshape(-1, 4).astype(float) for v in (p, q))
            i, j = (np.c_[v[:, :3] * v[:, 3:] / 255, v[:, 3]] for v in (i, j))
            e = ((i - j) ** 2).mean(); worst = min(worst, 99 if e == 0 else 10 * math.log10(65025 / e)); count['other pixels'] += 1
    elif H.ogg_info(H.mv_open(x, key)[0]) and H.ogg_info(H.mv_open(x, key)[0]) == H.ogg_info(H.mv_open(y, key)[0]):
        count['music of the same rate and length'] += 1; sound[0] += len(x); sound[1] += len(y)
    else:
        bad.append(n)
print(dict(count), f'lowest PSNR {worst:.1f}' if count['other pixels'] else '', f'music {sound}' if sound[0] else '')
if bad:
    sys.exit(f'{len(bad)} files differ: {bad[:5]}')

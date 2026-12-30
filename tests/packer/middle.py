#!/usr/bin/env python3
"""The middle picture mode keeps fine detail that "small" smears away, and is never larger than no loss."""
import ctypes as C
import io, sys
from pathlib import Path
import numpy as np
from PIL import Image
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/packer'))
import hrpack as H

def look(data):
    w, h, p = C.c_int32(), C.c_int32(), C.POINTER(C.c_uint8)()
    assert H.lib().hp_decode(data, C.c_uint64(len(data)), C.byref(w), C.byref(h), C.byref(p))
    a = np.frombuffer(C.string_at(p, w.value * h.value * 4), np.uint8).reshape(h.value, w.value, 4).astype(float); H.lib().hp_free(p)
    return a[..., :3] @ [.299, .587, .114]

def fine(y): return y[1:-1, 1:-1] - (y[:-2, 1:-1] + y[2:, 1:-1] + y[1:-1, :-2] + y[1:-1, 2:]) / 4

def lost(a, b):
    """What 90% of the blocks with detail lose at most."""
    a, b = fine(a), fine(b); h, w = (v // 16 * 16 for v in a.shape)
    f = lambda v: v[:h, :w].reshape(h // 16, 16, w // 16, 16).sum((1, 3))
    p, q = f(a * a), f(a * b); on = p >= 64
    return np.percentile(1 - q[on] / p[on], 90)

r = np.random.default_rng(3); y, x = np.mgrid[0:512, 0:640]
# A dark painted sky: faint grain that a low WebP quality flattens, and a few bright stars that hide it from an average.
sky = np.stack([30 + y / 20, 26 + x / 30, 60 + y / 9], -1) + r.normal(0, 2.2, (512, 640, 1)); sky[r.random((512, 640)) > .997] = 230
b = io.BytesIO(); Image.fromarray(np.clip(sky, 0, 255).astype(np.uint8)).save(b, 'PNG'); src = b.getvalue()
out = {m: H.picture(src, H.MODES.index(m))[0] for m in ('lossless', 'balanced', 'small')}
o = look(src); loss = {m: lost(o, look(d)) for m, d in out.items()}
print({m: (len(out[m]), round(float(loss[m]), 2)) for m in out})
assert loss['lossless'] == 0 and loss['balanced'] <= .27, loss
assert loss['small'] > .33, 'the example no longer shows the difference'
assert len(out['small']) < len(out['balanced']) <= len(out['lossless'])
# A tint over whole areas: dark, nearly grey, flat pictures, where every GPU block would be rounded to the same side.
dark = np.stack([21 + x / 400, 22 + y / 300, 27 + x / 500], -1) + r.normal(0, 1.2, (512, 640, 3)); dark[200:300, 200:400] = (78, 80, 85)
b = io.BytesIO(); Image.fromarray(np.clip(dark, 0, 255).astype(np.uint8)).save(b, 'PNG'); src = b.getvalue()
packed, info = H.picture(src, H.MODES.index('balanced'))[:2]
lib = H.lib(); lib.hp_blocks.restype = C.c_int64; lib.hp_shift.restype = C.c_float
rgba = np.asarray(Image.open(io.BytesIO(src)).convert('RGBA')); seen = C.create_string_buffer(rgba.nbytes)
assert lib.hp_blocks(rgba.tobytes(), 640, 512, 0, seen) > 0
even = lib.hp_shift(rgba.tobytes(), seen, 640, 512)
print('tint', round(H.tint(src, packed), 2), 'of blocks', round(even, 2))
assert H.tint(src, packed) <= H.TINT and even <= .3
warm = np.clip(rgba.astype(int) + (1, 0, 0, 0), 0, 255).astype(np.uint8)
assert lib.hp_shift(rgba.tobytes(), warm.tobytes(), 640, 512) > .9

# The mark for GPU blocks: large pictures that are only drawn, in the modes that may change pictures, and nothing else.
def png(a):
    b = io.BytesIO(); Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).save(b, 'PNG'); return b.getvalue()
def mark(src, mode, drawn=True):
    d = H.picture(src, H.MODES.index(mode), drawn=drawn)[0]
    return (d[6], d[5]) if d[:4] == b'HPIC' else (0, 0)
soft = np.stack([90 + x / 6, 60 + y / 5, 120 + (x + y) / 16], -1) + np.kron(r.normal(0, 8, (128, 160, 1)), np.ones((4, 4, 1)))
soft0 = np.stack([90 + x / 6, 60 + y / 5, 120 + (x + y) / 16], -1) + r.normal(0, 1.5, (512, 640, 3))
clear = np.dstack([soft, np.clip((x - 100) * 2, 0, 255)])
assert mark(png(soft), 'balanced') == (1, 4) and mark(png(clear), 'balanced') == (1, 5)
assert mark(png(soft), 'balanced', False)[0] == 0 and mark(png(soft), 'lossless')[0] == 0
assert mark(png(soft[:500, :500]), 'balanced')[0] == 0, 'under 262144 pixels'
assert mark(png((soft // 64) * 64), 'balanced')[0] == 0, 'few colours: a mask must stay exact'
assert mark(png(r.integers(0, 256, (512, 640, 3))), 'balanced')[0] == 0, 'noise loses too much'
print('dark grain', mark(src, 'balanced'), 'sky', mark(png(sky), 'balanced'), 'even grain', mark(png(soft0), 'balanced'))
assert mark(png(soft0), 'balanced')[0] == 0, 'single pixels of grain are smeared'
print('middle: all checks passed')

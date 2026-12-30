"""Makes small packed games for reader.cpp (called by run.sh): make.py WORK_FOLDER

The container and picture layouts are written here from their description in hpak.h and hpic.h, not by the
packer, so a mistake shared by packer and reader cannot hide."""
import hashlib, io, json, os, shutil, struct, subprocess, sys
from pathlib import Path
import numpy as np, zstandard
from PIL import Image

work = Path(sys.argv[1])
rng = np.random.default_rng(3)
KEY, HEADER = bytes(range(16)), bytes.fromhex('5250474d560000000003010000000000')
CHUNK, VOLUME = 128 << 10, 1 << 31


def fnv(path):
    h = 1469598103934665603
    for c in path.encode():
        h = ((h ^ (c + 32 if 65 <= c <= 90 else c)) * 1099511628211) % (1 << 64)
    return h


def frames(data):
    z = zstandard.ZstdCompressor(level=5, write_checksum=True)
    parts = [z.compress(data[i:i + CHUNK]) for i in range(0, len(data), CHUNK)]
    table = struct.pack(f'<{len(parts) + 2}I', 0x184D2A5E, 4 * len(parts), *map(len, parts)) if len(parts) > 1 else b''
    return table + b''.join(parts)


def container(www, files, second=(), sizes=None):
    """Writes hardrpg.pak and its parts; names in `second` go to the second 2 GB part. sizes: what files had before they were converted."""
    at, rows, dirs = [0, 0], [], {'': set()}
    parts = [(www / f'hardrpg.p{v:02}').open('wb') for v in range(2 if second else 1)]
    for rel, data in files.items():
        body = frames(data) if len(data) > 64 and not rel.endswith(('.png', '.rpgmvp')) else data
        body = body if len(body) < len(data) else data
        v = int(rel in second)
        parts[v].seek(at[v]); parts[v].write(body)
        rows.append((fnv(rel), (v * VOLUME + at[v]) // 16, len(body), len(data)))
        at[v] += (len(body) + 15) // 16 * 16
        p = rel.split('/')
        for i in range(len(p)):
            dirs.setdefault('/'.join(p[:i]), set()).add(p[i])
    table_at = 0
    if sizes is not None:
        by, v = {fnv(n): size for n, size in sizes.items()}, len(parts) - 1
        table_at = (v * VOLUME + at[v]) // 16
        loose = sorted((fnv(n), (www / n).stat().st_size, size) for n, size in sizes.items() if n not in files)
        parts[v].seek(at[v]); parts[v].write(b'HPSZ0001' + struct.pack('<2I', len(rows), len(loose)) +
            b''.join(struct.pack('<I', by.get(r[0], r[3])) for r in sorted(rows)) + b''.join(struct.pack('<Q2I', *x) for x in loose))
    for f in parts:
        f.close()
    names, table = b'', []
    for d in sorted(dirs):
        blob = b''.join(n.encode() + b'\0' for n in sorted(dirs[d]))
        table.append((fnv(d), len(names), len(blob)))
        names += blob
    (www / 'hardrpg.pak').write_bytes(b'HPAK0001' + struct.pack('<4I', len(rows), len(table), len(names), table_at) +
        b''.join(struct.pack('<Q3I', *r) for r in sorted(rows)) + b''.join(struct.pack('<Q2I', *t) for t in sorted(table)) + names)


def photo(w, h, alpha=None):
    y, x = np.mgrid[0:h, 0:w].astype(float)
    a = np.zeros((h, w, 4), np.uint8)
    for k in range(3):
        a[..., k] = np.clip(128 + 90 * np.sin(x / (40 + 9 * k)) * np.cos(y / (31 + 5 * k)), 0, 255)
    r = np.hypot(x - w / 2, y - h / 2) / (min(w, h) / 2)
    a[..., 3] = np.clip(400 * (1 - r), 0, 255) if alpha == 'soft' else np.where(r < .9, 255, 0) if alpha == 'holes' else 255
    return a


def png(a):
    b = io.BytesIO(); Image.fromarray(a).save(b, 'PNG'); return b.getvalue()
def webp(a, **how):
    b = io.BytesIO(); Image.fromarray(a).save(b, 'WEBP', **how); return b.getvalue()


def hpic(a, kind, size=None):
    """size: (width, height) the game sees, when the pixels are stored smaller."""
    h, w = a.shape[:2]
    if kind == 6:
        raw = body = webp(a, quality=95)
    else:
        al = a[..., 3:].astype(int)
        p = (a[..., :3].astype(int) * al + 127) // 255     # premultiplied
        q = lambda v, m: (v * m + 127) // 255
        if kind <= 3:
            r, g, b = p[..., 0], p[..., 1], p[..., 2]
            v = {1: q(r, 31) << 11 | q(g, 63) << 5 | q(b, 31),
                 2: (q(r, 31) << 11 | q(g, 31) << 6 | q(b, 31) << 1 | 1) * (al[..., 0] > 127),
                 3: q(r, 15) << 12 | q(g, 15) << 8 | q(b, 15) << 4 | q(al[..., 0], 15)}[kind]
            raw = v.astype('<u2').tobytes()
        else:                                              # one colour pair a block, from its darkest and lightest pixel
            out = []
            pad = lambda m: np.pad(m, ((0, -h % 4), (0, -w % 4), (0, 0)), 'edge')
            P, A = pad(p), pad(al)
            for y in range(0, P.shape[0], 4):
                for x in range(0, P.shape[1], 4):
                    c, k = P[y:y + 4, x:x + 4].reshape(16, 3), A[y:y + 4, x:x + 4].reshape(16)
                    if kind == 5:
                        hi, lo = int(k.max()), int(k.min())
                        steps = [hi, lo] + [((8 - i) * hi + (i - 1) * lo) // 7 for i in range(2, 8)] if hi > lo else [hi] * 8
                        bits = sum(int(np.argmin([abs(s - t) for s in steps])) << 3 * i for i, t in enumerate(k))
                        out.append(bytes((hi, lo)) + bits.to_bytes(6, 'little'))
                    lum = c.sum(1)
                    c0, c1 = ((int(t[0]) * 31 + 127) // 255 << 11 | (int(t[1]) * 63 + 127) // 255 << 5 | (int(t[2]) * 31 + 127) // 255
                              for t in (c[lum.argmax()], c[lum.argmin()]))
                    if c0 < c1: c0, c1 = c1, c0
                    e = [np.array(((t >> 11) * 255 // 31, (t >> 5 & 63) * 255 // 63, (t & 31) * 255 // 31)) for t in (c0, c1)]
                    pal = np.stack([*e, (2 * e[0] + e[1]) // 3, (e[0] + 2 * e[1]) // 3])
                    if c0 == c1: pal = pal[:1]
                    idx = ((c[:, None] - pal[None]) ** 2).sum(2).argmin(1)
                    out.append(struct.pack('<HHI', c0, c1, sum(int(t) << 2 * i for i, t in enumerate(idx))))
            raw = b''.join(out)
        body = zstandard.ZstdCompressor(compression_params=zstandard.ZstdCompressionParameters.from_level(5, window_log=18, write_checksum=True)).compress(raw)
    W, H = size or (w, h)
    return b'HPIC' + struct.pack('<BBH5I', 1, kind, 0, W, H, w, h, len(raw)) + body


def small(a, w, h):
    return np.asarray(Image.fromarray(a).resize((w, h), Image.LANCZOS))


wide, soft, holes, odd = photo(1280, 720), photo(640, 480, 'soft'), photo(576, 384, 'holes'), photo(131, 257, 'soft')
pictures = {                                   # name: (what the game sees, the file)
    'plain.png': (wide, png(wide)), 'lossless.png': (soft, webp(soft, lossless=True, exact=True)),
    'k565.png': (wide, hpic(wide, 1)), 'k5551.png': (holes, hpic(holes, 2)), 'k4444.png': (soft, hpic(soft, 3)),
    'bc1.png': (wide, hpic(wide, 4)), 'bc3.png': (soft, hpic(soft, 5)), 'webp.png': (soft, hpic(soft, 6)),
    'odd4444.png': (odd, hpic(odd, 3)), 'oddbc3.png': (odd, hpic(odd, 5)),
    'small565.png': (wide, hpic(small(wide, 960, 540), 1, (1280, 720))), 'smallwebp.png': (wide, hpic(small(wide, 960, 540), 6, (1280, 720)))}
files = {'img/pictures/' + n: d for n, (_, d) in pictures.items()}
files |= {'data/Map001.json': json.dumps({'events': list(range(300))}).encode(), 'data/empty.json': b'',
          'data/CommonEvents.json': json.dumps([hashlib.md5(b'%d' % i).hexdigest() for i in range(20000)]).encode(),
          'js/plugins/Plugin.js': b'// plugin\n' * 50, 'effects/Fire.efkefc': rng.bytes(5000), 'img/late/last.json': rng.bytes(700),
          'img/pictures/\u8857 100%.json': b'name'}

# Sounds, plain and encrypted, short enough for the container.
snd = work / 'snd'; snd.mkdir()
for n, codec in (('a', ['-c:a', 'libvorbis', '-f', 'ogg']), ('wav', ['-c:a', 'pcm_s16le', '-f', 'wav'])):
    subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-f', 'lavfi', '-i', 'anoisesrc=r=44100:seed=5:duration=2', '-ac', '2', *codec, snd / n], check=True)
    d = (snd / n).read_bytes()
    files[f'audio/bgm/{n}.ogg'] = d
    files[f'audio/bgm/{n}.rpgmvo'] = HEADER + bytes(x ^ y for x, y in zip(d, KEY)) + d[16:]

def game(name, packed=True, **how):
    www = work / name; www.mkdir()
    def put(rel, data):
        (www / rel).parent.mkdir(parents=True, exist_ok=True); (www / rel).write_bytes(data)
    put('index.html', b'<html></html>'); put('js/rpg_core.js', b'// core')
    put('data/System.json', json.dumps({'encryptionKey': KEY.hex()}).encode())
    if packed:
        container(www, files, **how)
    else:
        for rel, d in files.items(): put(rel, d)
    return www

files |= {f'save/{n}': b'packed ' + n.encode() for n in ('file1.rpgsave', 'global.rpgsave', 'file1.rmmzsave')}     # never made by the packer
game('loose', packed=False)
game('packed', second=('img/late/last.json',))
sized = game('sized', second=('img/late/last.json',), sizes={'img/pictures/' + next(iter(pictures)): 12558, 'data/CommonEvents.json': 11501, 'data/System.json': 777, 'img/late/last.json': 5})
with (work / 'files.txt').open('w') as a, (work / 'pictures.txt').open('w') as b:
    for i, (rel, d) in enumerate(files.items()):
        (work / f'{i}.want').write_bytes(d); a.write(f'{rel}\t{work}/{i}.want\n')
    for n, (px, _) in pictures.items():
        (work / (n + '.rgba')).write_bytes(px.tobytes()); b.write(f'img/pictures/{n}\t{work}/{n}.rgba\n')

# Every way a copy can be incomplete or damaged.
def broken(name, change):
    www = work / 'broken' / name
    shutil.copytree(work / 'packed', www); change(www)
(work / 'broken').mkdir()
size = lambda p: p.stat().st_size
def flip(p, at):
    d = bytearray(p.read_bytes()); d[at] ^= 0x55; p.write_bytes(d)
broken('index-missing', lambda w: (w / 'hardrpg.pak').unlink())
broken('index-empty', lambda w: os.truncate(w / 'hardrpg.pak', 0))
broken('index-header-only', lambda w: os.truncate(w / 'hardrpg.pak', 24))
broken('index-cut', lambda w: os.truncate(w / 'hardrpg.pak', size(w / 'hardrpg.pak') - 1))
broken('index-magic', lambda w: flip(w / 'hardrpg.pak', 3))
broken('index-count', lambda w: flip(w / 'hardrpg.pak', 11))
broken('index-order', lambda w: flip(w / 'hardrpg.pak', 24 + 20 * 5 + 7))
broken('index-place', lambda w: flip(w / 'hardrpg.pak', 24 + 11))
broken('part-missing', lambda w: (w / 'hardrpg.p00').unlink())
broken('part-cut', lambda w: os.truncate(w / 'hardrpg.p00', size(w / 'hardrpg.p00') // 2))
broken('last-part-missing', lambda w: (w / 'hardrpg.p01').unlink())
broken('last-part-cut', lambda w: os.truncate(w / 'hardrpg.p01', size(w / 'hardrpg.p01') - 1))
shutil.copytree(sized, work / 'broken/sizes-cut'); os.truncate(work / 'broken/sizes-cut/hardrpg.p01', size(sized / 'hardrpg.p01') - 1)
# One changed byte in the middle of the large event list: only that file is lost.
www = work / 'flipped'; shutil.copytree(work / 'packed', www)
d = (www / 'hardrpg.p00').read_bytes(); body = frames(files['data/CommonEvents.json']); at = d.find(body[:200]); assert at >= 0
flip(www / 'hardrpg.p00', at + len(body) // 2)

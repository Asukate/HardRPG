#!/usr/bin/env python3
"""HardRPG game packer (prototype): a smaller, ready-to-play copy of an RPG Maker game for the Vita.

  hrpack.py GAME_FOLDER NEW_FOLDER [--pictures lossless|balanced|small] [--sound keep|small] [--leave-out PATTERN] [--no-saves]
  hrpack.py GAME_FOLDER --estimate 300      # sample 300 files per kind, write nothing
  hrpack.py --many OUT_FOLDER FOLDER...     # every game found in these folders, each to OUT_FOLDER/<its name>

The game folder is only ever read. The copy is written to a new folder and gets its final name after
every file was checked; run the same command again to go on after an interruption.

  --pictures lossless  every pixel stays as it is
             balanced  full size, each picture in the smallest form that keeps its fine detail
                       and colour (default)
             small     as small as possible; large painted pictures look visibly softer
             (same, fast: 16-bit pixels, GPU blocks; for comparisons)
  --sound    keep      sound stays as it is (default)
             small     Ogg music above 128 kbit/s is encoded again at about 96 kbit/s
  --many               one game after the other; a game that fails does not stop the rest, a copy that is already
                       there is skipped (--replace packs it again), a full disk stops, and the same command goes on
  --full-size          do not store large MV/MZ pictures at the size the Vita shows

Needs Python 3.9+, tools/packer/build.sh once (libwebp, libzstd), the zstandard module, and ffmpeg for
--sound small. Copyright (C) 2026 Asukate - GNU General Public License v3."""
import argparse, collections, ctypes as C, errno, fnmatch, functools, hashlib, json, math, os, random, re, shutil, struct, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

VERSION = 1
PICTURES = {'.png', '.png_', '.rpgmvp', '.jpg', '.jpeg', '.bmp', '.webp'}
SOUNDS = {'.ogg', '.ogg_', '.rpgmvo'}
ALL_SOUNDS = SOUNDS | {'.wav', '.mp3', '.mp3_', '.mid', '.midi', '.wma', '.m4a', '.m4a_', '.rpgmvm'}
# Opened by other libraries than the runtimes' own file layer: these need a real file.
BY_PATH = {'.ttf', '.otf', '.ttc', '.woff', '.woff2', '.webm', '.mp4', '.ogv', '.avi', '.wmv', '.mpg', '.mpeg', '.mkv', '.mov', '.m4v'}
BIG = 256 << 20
MODES = ['lossless', 'same', 'fast', 'small', 'balanced']
KINDS = ['original', 'lossless WebP', '16-bit', 'GPU blocks', 'lossy WebP']
# The PC player of an MV/MZ game, next to index.html or one folder above www.
PLAYER = re.compile(r'(nw(_elf)?\.dll|node\.dll|ffmpeg(sumo)?\.dll|lib(egl|glesv2)\.dll|d3dcompiler_\d+\.dll|vk_swiftshader.*|vulkan-1\.dll|dxcompiler\.dll|dxil\.dll|'
                    r'(resources|nw_\w+)\.pak|icudtl\.dat|natives_blob\.bin|(v8_context_)?snapshot(_blob)?\.bin|v8_context_snapshot\.bin|'
                    r'notification_helper\.exe|credits\.html|debug\.log|pdf\.dll|libexif\.dll|natives_blob\.bin|chromedriver\.exe|nwjc\.exe|payload\.exe)$', re.I)
PLAYER_DIRS = {'locales', 'swiftshader', 'pnacl'}
SHEETS = ('tilesets', 'autotiles', 'characters', 'system', 'animations', 'sv_actors', 'faces', 'face', 'icons', 'iconset',
          'windowskins', 'enemies', 'sv_enemies', 'battlers', 'sheet')
READ = ('characters', 'system', 'face', 'icon', 'windowskins')


class Options(C.Structure):
    _fields_ = [(n, C.c_int32) for n in ('mode', 'webp', 'storedW', 'storedH')] + \
               [(n, C.c_float) for n in ('shown', 'minPsnr', 'minSsim')] + [('drawn', C.c_int32)]


class Result(C.Structure):
    _fields_ = [('data', C.c_void_p), ('size', C.c_uint64)] + \
               [(n, C.c_int32) for n in ('kind', 'width', 'height', 'storedW', 'storedH', 'colours')] + \
               [(n, C.c_float) for n in ('psnr', 'ssim', 'bcPsnr', 'bcSsim', 'ditherPsnr', 'ditherSsim')] + \
               [(n, C.c_uint64) for n in ('losslessSize', 'ditherSize', 'bcSize')]


LIB = None


def lib():
    global LIB
    if LIB is None:
        path = Path(os.environ.get('HRPACK_LIB') or Path(__file__).with_name('encode.so'))
        if not path.exists():
            sys.exit(f'{path} is missing: run tools/packer/build.sh first')
        LIB = C.CDLL(str(path))
        LIB.hp_free.argtypes = [C.c_void_p]
        LIB.hp_rgss.argtypes = [C.c_void_p, C.c_uint64, C.c_uint32]
    return LIB


def rgss_crypt(data, key):
    buf = C.create_string_buffer(bytes(data), len(data))
    lib().hp_rgss(buf, len(data), key & 0xffffffff)
    return buf.raw


def picture(data, mode, webp=True, stored=(0, 0), shown=1.0, drawn=False):
    """(new bytes, Result) or None for something that is not a still picture."""
    r = Result()
    o = Options(mode, int(webp), *stored, shown, 33.0, 0.85, int(drawn))
    if not lib().hp_picture(data, C.c_uint64(len(data)), C.byref(o), C.byref(r)):
        return None
    out = C.string_at(r.data, r.size)
    lib().hp_free(r.data)
    return out, r


# ---- MV/MZ file encryption: only ever with the key the game ships -----------------------------------------------------
HEADER = bytes.fromhex('5250474d560000000003010000000000')


TINT = .6       # as in encode.cpp: levels of 255, averaged over 64x64 pixels

def tint(original, packed):
    """How far whole areas of a packed picture are off in colour."""
    lib().hp_tint.restype = C.c_float
    return lib().hp_tint(original, C.c_uint64(len(original)), packed, C.c_uint64(len(packed)))


def mv_key(www):
    try:
        text = (www / 'data/System.json').read_text('utf-8-sig', 'replace')
    except OSError:
        return None
    m = re.search(r'"encryptionKey"\s*:\s*"([0-9a-fA-F]{32})"', text)
    return bytes.fromhex(m[1]) if m else None


def mv_open(data, key):
    if data[:5] == b'RPGMV' and len(data) >= 32 and key:
        return bytes(a ^ b for a, b in zip(data[16:32], key)) + data[32:], data[:16]
    return data, None


def mv_close(data, header, key):
    return header + bytes(a ^ b for a, b in zip(data[:16], key)) + data[16:] if header else data


# ---- RGSS archives ----------------------------------------------------------------------------------------------------
def rgss_members(path):
    """[(raw name, offset, size, key)] of a .rgssad/.rgss2a (version 1) or .rgss3a (version 3)."""
    out, size = [], path.stat().st_size
    with path.open('rb') as f:
        head = f.read(8)
        if head[:7] != b'RGSSAD\0' or head[7] not in (1, 3):
            raise ValueError(f'{path.name}: not an RGSS archive')
        if head[7] == 3:
            k = (struct.unpack('<I', f.read(4))[0] * 9 + 3) & 0xffffffff
            while True:
                off, n, key, length = (x ^ k for x in struct.unpack('<4I', f.read(16)))
                if not off:
                    break
                name = f.read(length)
                out.append((bytes(c ^ (k >> 8 * (i & 3) & 255) for i, c in enumerate(name)), off, n, key))
        else:
            k = 0xDEADCAFE
            step = lambda k: (k * 7 + 3) & 0xffffffff
            pos = 8
            while pos + 8 < size:
                f.seek(pos)
                length = struct.unpack('<I', f.read(4))[0] ^ k
                k = step(k)
                if length > 4096:
                    raise ValueError(f'{path.name}: damaged archive')
                name = bytearray(f.read(length))
                for i in range(length):
                    name[i] ^= k & 255
                    k = step(k)
                n = struct.unpack('<I', f.read(4))[0] ^ k
                k = step(k)
                out.append((bytes(name), pos + 8 + length, n, k))
                pos += 8 + length + n
    return head[7], out


def rgss_write(path, version, members, load):
    """members: [(raw name, item)], load(item) -> bytes. Version 3 stores equal contents once."""
    with path.open('wb') as f:
        if version == 1:
            f.write(b'RGSSAD\0\1')
            k = 0xDEADCAFE
            step = lambda k: (k * 7 + 3) & 0xffffffff
            for name, item in members:
                data = load(item)
                f.write(struct.pack('<I', len(name) ^ k)); k = step(k)
                enc = bytearray(name)
                for i in range(len(enc)):
                    enc[i] ^= k & 255
                    k = step(k)
                f.write(enc)
                f.write(struct.pack('<I', len(data) ^ k)); k = step(k)
                f.write(rgss_crypt(data, k))
            return
        seed = 0x48525047
        k = (seed * 9 + 3) & 0xffffffff
        f.write(b'RGSSAD\0\3' + struct.pack('<I', seed))
        table = 12 + sum(16 + len(n) for n, _ in members) + 16
        f.write(b'\0' * (table - 12))
        at, seen, rows = table, {}, []
        for name, item in members:
            data = load(item)
            h = hashlib.sha256(data).digest()
            if h not in seen:
                key = (0x1234567 + len(seen) * 0x9E3779B1) & 0xffffffff
                f.write(rgss_crypt(data, key))
                seen[h] = (at, len(data), key)
                at += len(data)
                if at >= 1 << 32:
                    raise ValueError('archive would pass 4 GB')
            rows.append((name, *seen[h]))
        f.seek(12)
        for name, off, n, key in rows:
            f.write(struct.pack('<4I', off ^ k, n ^ k, key ^ k, len(name) ^ k))
            f.write(bytes(c ^ (k >> 8 * (i & 3) & 255) for i, c in enumerate(name)))
        f.write(struct.pack('<4I', k, k, k, k))


# ---- the container for small files (backends/mvmz/runtime/src/hpak.h) -------------------------------------------------
def fnv(path):
    h = 1469598103934665603
    for c in os.fsencode(path):
        h = ((h ^ (c + 32 if 65 <= c <= 90 else c)) * 1099511628211) & 0xffffffffffffffff
    return h


VOLUME = 1 << 31


CHUNK, TABLE = 128 << 10, 0x184D2A5E


def container_write(folder, files, load, raw=lambda rel: False):
    """files: [relative path]; load(path) -> bytes; raw(path): keep it uncompressed. Writes hardrpg.pak and hardrpg.pNN."""
    import zstandard
    z = zstandard.ZstdCompressor(level=19, write_checksum=True)
    rows, seen, dirs, at, volume, out = {}, {}, collections.defaultdict(set), 0, -1, None
    dirs['']
    for rel in files:
        data = load(rel)
        plain = raw(rel) or Path(rel).suffix.lower() in PICTURES
        digest = hashlib.sha256(data).digest(), plain
        if digest not in seen:
            body = data
            if len(data) > 64 and data[:4] != b'HPIC' and not plain:
                # In pieces of 128 KB behind a table of their sizes: see hpak.h.
                packed = [z.compress(data[i:i + CHUNK]) for i in range(0, len(data), CHUNK)]
                if len(packed) > 1:
                    packed.insert(0, struct.pack(f'<{len(packed) + 2}I', TABLE, 4 * len(packed), *map(len, packed)))
                packed = b''.join(packed)
                if len(packed) * 10 < len(data) * 9:
                    body = packed
            if len(body) >= VOLUME:
                raise ValueError(f'{rel}: too large for the container')
            if at // VOLUME != (at + len(body)) // VOLUME:
                at = (at // VOLUME + 1) * VOLUME
            if at // VOLUME != volume:
                if out: out.close()
                volume = at // VOLUME
                out = (folder / f'hardrpg.p{volume:02}').open('wb')
            out.seek(at % VOLUME)
            out.write(body)
            seen[digest] = (at // 16, len(body), len(data))
            at += (len(body) + 15) // 16 * 16
        h = fnv(rel)
        if h in rows:
            raise ValueError(f'{rel}: two files with the same name (or a hash clash)')
        rows[h] = seen[digest]
        parts = rel.split('/')
        for i in range(len(parts)):
            dirs['/'.join(parts[:i])].add(parts[i])
    if out: out.close()
    names, table = b'', []
    for d in sorted(dirs):
        blob = b''.join(os.fsencode(n) + b'\0' for n in sorted(dirs[d]))
        table.append((fnv(d), len(names), len(blob)))
        names += blob
    if len({t[0] for t in table}) != len(table):
        raise ValueError('two folders with the same name')
    with (folder / 'hardrpg.pak').open('wb') as f:
        f.write(b'HPAK0001' + struct.pack('<4I', len(rows), len(table), len(names), 0))
        for h in sorted(rows):
            f.write(struct.pack('<Q3I', h, *rows[h]))
        for t in sorted(table):
            f.write(struct.pack('<Q2I', *t))
        f.write(names)


def container_sizes(folder, original, loose):
    """Notes in a finished container how large its files were before they were converted: some games compare the sizes of
    their files (hpak.h). original: {path in it: size}; loose: {path of a file next to it: (size now, size before)}."""
    index = bytearray((folder / 'hardrpg.pak').read_bytes())
    n, old = struct.unpack_from('<I', index, 8)[0], struct.unpack_from('<I', index, 20)[0]
    if old:
        raise ValueError('this container has its sizes already')
    rows = list(struct.iter_unpack('<Q3I', index[24:24 + 20 * n]))
    known = {fnv(p): s for p, s in original.items()}
    others = sorted((fnv(p), now, was) for p, (now, was) in loose.items() if now != was and max(now, was) < 1 << 32)
    table = b'HPSZ0001' + struct.pack('<2I', n, len(others)) + b''.join(struct.pack('<I', known.get(r[0], r[3])) for r in rows) + \
        b''.join(struct.pack('<Q2I', *x) for x in others)
    at = max(r[1] * 16 + r[2] for r in rows)
    at = (at + 15) // 16 * 16
    if at // VOLUME != (at + len(table)) // VOLUME:
        at = (at // VOLUME + 1) * VOLUME
    with (folder / f'hardrpg.p{at // VOLUME:02}').open('r+b' if at % VOLUME else 'wb') as f:
        f.seek(at % VOLUME)
        f.write(table)
    struct.pack_into('<I', index, 20, at // 16)
    (folder / 'hardrpg.pak').write_bytes(index)


def container_sizes_read(folder):
    """({hash: size before}, {hash: (now, before)}), or None in a container without them."""
    index = (folder / 'hardrpg.pak').read_bytes()
    n, at = struct.unpack_from('<I', index, 8)[0], struct.unpack_from('<I', index, 20)[0]
    if not at:
        return None
    with (folder / f'hardrpg.p{at * 16 // VOLUME:02}').open('rb') as f:
        f.seek(at * 16 % VOLUME)
        table = f.read()
    if table[:8] != b'HPSZ0001' or struct.unpack_from('<I', table, 8)[0] != n or len(table) != 16 + 4 * n + 16 * struct.unpack_from('<I', table, 12)[0]:
        raise ValueError('damaged container')
    return dict(zip((r[0] for r in struct.iter_unpack('<Q3I', index[24:24 + 20 * n])), struct.unpack_from(f'<{n}I', table, 16))), \
        {r[0]: r[1:] for r in struct.iter_unpack('<Q2I', table[16 + 4 * n:])}


def container_read(folder):
    """{hash: loader} for checking a finished container."""
    import zstandard
    index = (folder / 'hardrpg.pak').read_bytes()
    n = struct.unpack_from('<I', index, 8)[0]
    def load(row):
        block, size, raw = row
        with (folder / f'hardrpg.p{block * 16 // VOLUME:02}').open('rb') as f:
            f.seek(block * 16 % VOLUME)
            data = f.read(size)
        if size == raw:
            return data
        z, n = zstandard.ZstdDecompressor(), (raw + CHUNK - 1) // CHUNK
        if n == 1:
            return z.decompress(data, max_output_size=raw)
        magic, length, *sizes = struct.unpack_from(f'<{n + 2}I', data)
        at, out = 8 + 4 * n, []
        if (magic, length) != (TABLE, 4 * n) or at + sum(sizes) != size:
            raise ValueError('damaged container')
        for s in sizes:
            out.append(z.decompress(data[at:at + s], max_output_size=CHUNK))
            at += s
        return b''.join(out)
    return {row[0]: row[1:] for row in struct.iter_unpack('<Q3I', index[24:24 + 20 * n])}, load


def container_names(folder):
    """Every file in a container, by its path."""
    index = (folder / 'hardrpg.pak').read_bytes()
    n, dirs = struct.unpack_from('<2I', index, 8)
    files = {r[0] for r in struct.iter_unpack('<Q3I', index[24:24 + 20 * n])}
    table = {r[0]: r[1:] for r in struct.iter_unpack('<Q2I', index[24 + 20 * n:24 + 20 * n + 16 * dirs])}
    names, out = index[24 + 20 * n + 16 * dirs:], []
    def walk(d):
        at, size = table[fnv(d)]
        for name in names[at:at + size].split(b'\0')[:-1]:
            p = (d + '/' if d else '') + os.fsdecode(name)
            if fnv(p) in files:
                out.append(p)
            if fnv(p) in table:
                walk(p)
    walk('')
    if len(out) != n:
        raise ValueError('damaged container')
    return out


# ---- sound -----------------------------------------------------------------------------------------------------------
def ogg_info(data):
    """(rate, samples, seconds) of an Ogg Vorbis file."""
    i = data.find(b'\x01vorbis')
    last = data.rfind(b'OggS')
    if data[:4] != b'OggS' or i < 0 or last < 0:
        return None
    rate = struct.unpack_from('<I', data, i + 12)[0]
    samples = struct.unpack_from('<q', data, last + 6)[0]
    return (rate, samples, samples / rate) if rate and samples > 0 else None


def smaller_ogg(data):
    """Same length, rate and loop tags, or None when it is not worth it or does not come out the same."""
    info = ogg_info(data)
    if not info or info[2] < 5 or len(data) * 8 / info[2] < 128000:
        return None
    with tempfile.TemporaryDirectory(prefix='hrpack-') as t:
        a, b = Path(t, 'a.ogg'), Path(t, 'b.ogg')
        a.write_bytes(data)
        p = subprocess.run(['ffmpeg', '-v', 'error', '-i', a, '-map', '0:a:0', '-map_metadata', '0:s:a:0', '-c:a', 'libvorbis',
                            '-q:a', '2', '-threads', '1', b], capture_output=True)
        if p.returncode:
            return None
        out = b.read_bytes()
    new = ogg_info(out)
    # A loop point is a sample number: the rate and the length must not move.
    if not new or new[:2] != info[:2] or len(out) > len(data) * 0.85:
        return None
    tag = lambda d: sorted(re.findall(rb'LOOP(?:START|LENGTH|END)=\d+', d[:65536], re.I))
    return out if [x.upper() for x in tag(data)] == [x.upper() for x in tag(out)] else None


# ---- what a game is ---------------------------------------------------------------------------------------------------
def rgss_ini(p):
    """The game's own ini: Game.ini, or named after a renamed Game.exe."""
    try:
        t = p.read_bytes()[:4096].replace(b'\0', b'').lower()
    except OSError:
        return False
    return p.name.lower() == 'game.ini' or (b'[game]' in t and (b'rgss' in t or b'scripts=' in t))


def marshal_strings(data):
    """The short texts in a Ruby data file, in lower case, up to their first dot."""
    out = set()
    for m in re.finditer(rb'"([\x06-\x7f])', data):
        s = data[m.end():m.end() + m[1][0] - 5]
        try:
            out.add(s.decode('utf-8').lower().split('.')[0])
        except UnicodeDecodeError:
            pass
    return out - {''}


def is_save(rel):
    """A saved game or its settings, by the names the engines and games use."""
    parts = rel.lower().split('/')
    top = parts[1:] if parts[0] == 'www' else parts
    return bool(re.fullmatch(r'save.*\.r[xv]data2?|.*\.(rpgsave|rmmzsave)', parts[-1]) or
                len(top) == 1 and re.fullmatch(r'[^.]*save[^.]*(\.(r[xv]data2?|dat|sav|bak))?', top[0]) or
                len(top) > 1 and re.fullmatch(r'saves?(files?|_.*)?|userdata', top[0]) or
                len(top) == 2 and re.fullmatch(r'backups?', top[0]) and re.search(r'\.r[xv]data2?$', top[1]))


class Game:
    leave_out, no_saves = (), False      # patterns of paths inside the game folder; whether saves are copied
    few_files = True                     # all that the runtimes read goes into the container, not only an MV/MZ game's pictures and data

    def __init__(self, root):
        self.root = root
        pages = [p.parent for p in [root / 'www/index.html', root / 'index.html', *root.glob('*/www/index.html'), *root.glob('*/index.html')]
                 if (p.parent / 'js').is_dir() and (p.parent / 'data').is_dir()]
        inis = [p.parent for p in [*root.glob('*'), *root.glob('*/*')] if p.suffix.lower() == '.ini' and rgss_ini(p)]
        self.www = pages[0] if pages else None
        self.home = self.www or (inis[0] if inis else None)
        if self.home is None:
            sys.exit('Not an RPG Maker XP, VX, VX Ace, MV or MZ game (no js/ + data/ folder and no .ini naming RGSS data)')
        self.engine = 'MV/MZ' if self.www else 'RGSS'
        self.key = mv_key(self.www) if self.www else None
        self.shown, self.screen = 1.0, None
        self.zoomed, self.decoded = set(), set()
        if self.www:
            self.decoded = self.decoded_pictures()
            self.screen = self.mv_screen()
            self.shown = min(1.0, 960 / self.screen[0], 544 / self.screen[1])
            self.zoomed = self.zoomed_pictures()

    def mv_screen(self):
        w, h = 816, 624
        try:
            a = json.loads((self.www / 'data/System.json').read_text('utf-8-sig', 'replace')).get('advanced') or {}
            w, h = int(a.get('screenWidth', w)), int(a.get('screenHeight', h))
        except (ValueError, OSError):
            pass
        try:
            s = (self.www / 'js/plugins.js').read_text('utf-8-sig', 'replace')
            for p in json.loads(s[s.index('['):s.rindex(']') + 1]):
                q = {k.lower().replace(' ', ''): v for k, v in (p.get('parameters') or {}).items()} if p.get('status') else {}
                for a, b in (('screenwidth', 'screenheight'), ('gamewidth', 'gameheight'), ('画面宽度', '画面高度')):
                    try:
                        x, y = int(q[a]), int(q[b])
                    except (KeyError, ValueError, TypeError):
                        continue
                    if x >= 320 and y >= 240:
                        w, h = x, y
        except (ValueError, OSError):
            pass
        return w, h

    def decoded_pictures(self):
        """Pictures that an animated PNG plugin (ApngPicture and others) is told to open: it decodes them itself, still ones too, and stops at anything but a PNG."""
        try:
            s = (self.www / 'js/plugins.js').read_text('utf-8-sig', 'replace')
            on = [p for p in json.loads(s[s.index('['):s.rindex(']') + 1]) if p.get('status') and 'apng' in str(p.get('name')).lower()]
        except (ValueError, OSError):
            return set()
        return {n.split('/')[-1].lower() for p in on for v in (p.get('parameters') or {}).values() for n in re.findall(r'FileName[\\"]*\s*:[\\"\s]*([^\\"]+)', str(v))}

    def zoomed_pictures(self):
        """Pictures an event shows larger than 100%: these keep their full size."""
        out = set()
        def commands(node, shown):
            if isinstance(node, list):
                here = {} if node and isinstance(node[0], dict) and 'code' in node[0] else shown
                for x in node:
                    commands(x, here)
            elif isinstance(node, dict):
                p = node.get('parameters')
                if node.get('code') in (231, 232) and isinstance(p, list) and len(p) >= 8:
                    if node['code'] == 231:
                        shown[p[0]] = str(p[1]).lower()
                    if any(isinstance(v, (int, float)) and abs(v) > 100 for v in p[6:8]) and p[0] in shown:
                        out.add(shown[p[0]])
                else:
                    for x in node.values():
                        if isinstance(x, (list, dict)):
                            commands(x, shown)
        for f in sorted((self.www / 'data').glob('*.json')):
            if re.fullmatch(r'(Map\d+|CommonEvents|Troops)\.json', f.name):
                try:
                    commands(json.loads(f.read_text('utf-8-sig', 'replace')), {})
                except (ValueError, OSError):
                    pass
        return out

    def dropped(self, rel, have):
        """Why the game never opens this file, or None."""
        parts = rel.split('/')
        name = parts[-1]
        low = rel.lower()
        if any(fnmatch.fnmatchcase(low, g.lower()) for g in self.leave_out):
            return 'left out, as asked'
        if self.no_saves and is_save(rel):
            return 'saves'
        if '.git' in parts[:-1]:
            return 'version control'
        if '__MACOSX' in rel.split('/') or name.lower() in ('thumbs.db', 'desktop.ini', '.ds_store') or name.lower().endswith('.pdb'):
            return 'system leftovers'
        if self.www:
            for base in {self.www, self.www.parent} if self.www != self.root else {self.www}:
                try:
                    p = Path(self.root, rel).relative_to(base).as_posix().split('/')
                except ValueError:
                    continue
                if (len(p) == 1 and (PLAYER.search(name) or name.lower().endswith(('.exe', '.exe.bak')))) or \
                   (len(p) > 1 and p[0].lower() in PLAYER_DIRS):
                    return 'PC player'
            m = re.match(r'(.*)\.(m4a|rpgmvm|m4a_)$', rel, re.I)
            if m and any((m[1] + e).lower() in have for e in ('.ogg', '.rpgmvo', '.ogg_')):
                return 'second copy of the sound'
            if self.few_files and self.prefix and not rel.startswith(self.prefix):
                a, b = self.root / rel, self.www / os.path.relpath(rel, os.path.dirname(self.prefix[:-1]) or '.')
                if b.is_file() and a.stat().st_size == b.stat().st_size < BIG and a.read_bytes() == b.read_bytes():
                    return 'second copy beside www'
        elif re.search(r'\.rgss(ad|2a|3a)\.(old|bak|orig)$', name, re.I):
            return 'old archive'
        return None

    def drawn(self, rel):
        """An MV/MZ picture the game only draws (rules.js: drawn). Faces, characters and system pictures are read or copied by scripts."""
        folders = rel.lower().split('/')[:-1]
        return bool(self.www) and 'img' in folders and not any(s in f for f in folders for s in READ)

    def stored_size(self, rel, w, h):
        """The size a large MV/MZ picture has on the Vita, or (0, 0) to keep it full size."""
        if not self.www or self.shown >= 0.96 or w * h < 262144 or max(w, h) < 512:
            return 0, 0
        folders = rel.lower().split('/')[:-1]
        if any(s in f for f in folders for s in SHEETS):
            return 0, 0
        stem = Path(rel).name.split('.')[0]
        if stem.lower() in self.zoomed or stem.startswith(('$', '!')) or re.search(r'sheet|_\d+x\d+$|\[\d+[x,-]\d+\]', stem, re.I):
            return 0, 0
        known = {'pictures', 'parallaxes', 'battlebacks1', 'battlebacks2', 'titles1', 'titles2'}
        near = 0.9 * self.screen[0] <= w and 0.9 * self.screen[1] <= h and w <= 2 * self.screen[0] and h <= 2 * self.screen[1]
        if not known & set(folders) and not near:
            return 0, 0
        s = min(self.shown, 2048 / w, 2048 / h)
        return max(1, math.ceil(w * s)), max(1, math.ceil(h * s))

    def in_container(self, rel):
        """Files only the runtime's own file layer reads; the launcher and the players read the rest."""
        if self.few_files:
            return self.in_big_container(rel)
        if not self.www or not rel.startswith(self.prefix):
            return False
        p = rel[len(self.prefix):].lower().split('/')
        return (len(p) > 1 and Path(p[-1]).suffix in PICTURES | {'.json'} and p[-1] != 'system.json' and
                p[0] not in ('js', 'fonts', 'audio', 'movies', 'save', 'saves', 'icon', 'effects') and
                not (p[0] == 'img' and p[1] in ('titles1', 'titles2')))

    def in_big_container(self, rel):
        if not rel.startswith(self.prefix):
            return False
        local = rel[len(self.prefix):]
        p, ext = local.lower().split('/'), Path(local.lower()).suffix
        stem = Path(p[-1]).name.split('.')[0]
        if len(p) < 2 or is_save(local) or ext in BY_PATH or len(p) == 2 and ext in ('.exe', '.dll', '.ini', '.bat', '.so') or \
                (self.root / rel).stat().st_size >= BIG:
            return False
        bgm = p[:2] == ['audio', 'bgm'] and (stem in self.system_music or 'title' in stem)      # the launcher plays the title music
        if not self.www:
            # The launcher tells the games apart by their system data, and shows their title pictures.
            return not (bgm or p[0] in ('mkxp', 'steam_settings') or p[0] == 'data' and len(p) == 2 and stem in ('system', 'scripts') or
                        p[0] == 'graphics' and (p[1].startswith('titles') and len(p) == 3 or p[-1].startswith('title')))
        if ext in ALL_SOUNDS:
            with (self.root / rel).open('rb') as f:
                raw = f.read(64)
            head = mv_open(raw, self.key)[0]
            if head[:5] == b'RPGMV' and raw[44:51] == b'\1vorbis':
                head = b'OggS'       # the runtime finds the key, this tool does not
            # What plays a sound goes by its contents, and only these two can start in the middle of a container.
            return not bgm and (head[:4] == b'OggS' or ext in ('.mp3', '.mp3_') and (head[:3] == b'ID3' or len(head) > 1 and head[0] == 255 and head[1] >= 224))
        return p[-1] != 'system.json' and p[0] not in ('fonts', 'movies', 'icon') and (p[0] != 'js' or p[1] == 'plugins' and len(p) > 2) and \
            not (p[0] == 'img' and p[1] in ('titles1', 'titles2') and (not self.titles or stem in self.titles))

    @functools.cached_property
    def titles(self):
        """The two pictures of an MV/MZ title screen."""
        try:
            s = json.loads((self.www / 'data/System.json').read_text('utf-8-sig', 'replace'))
            return {str(s.get(k) or '').lower().split('.')[0] for k in ('title1Name', 'title2Name')}
        except (ValueError, OSError, AttributeError):
            return set()

    def raw_in_container(self, rel):
        """Stored as it is, so that it can be read from any point on."""
        return self.few_files and not self.www or Path(rel).suffix.lower() in ALL_SOUNDS

    @functools.cached_property
    def system_music(self):
        """The music the system data names (title, battle and so on), by the start of its file name."""
        if self.www:
            try:
                return {str(json.loads((self.www / 'data/System.json').read_text('utf-8-sig', 'replace'))['titleBgm']['name']).lower().split('.')[0]}
            except (ValueError, OSError, KeyError, TypeError):
                return set()
        system = re.compile(r'data/system\.r[xv]data2?', re.I)
        for f in sorted(self.home.iterdir()):
            if f.is_dir() and f.name.lower() == 'data':
                data = next((x.read_bytes() for x in sorted(f.iterdir()) if system.fullmatch('data/' + x.name)), None)
                if data:
                    return marshal_strings(data)
        for f in sorted(self.home.iterdir()):
            if re.search(r'\.rgss(ad|2a|3a)$', f.name, re.I) and f.is_file():
                for name, at, n, key in rgss_members(f)[1]:
                    if system.fullmatch(name.decode('utf-8', 'replace').replace('\\', '/')):
                        with f.open('rb') as h:
                            h.seek(at)
                            return marshal_strings(rgss_crypt(h.read(n), key))
        return set()

    @property
    def prefix(self):
        r = self.home.relative_to(self.root).as_posix()
        return '' if r == '.' else r + '/'


class Packer:
    def __init__(self, game, args):
        self.g, self.a = game, args
        self.mode = MODES.index(args.pictures)

    # For testcopy.py: files with the same bytes but another rule, a look at each result, more for the report.
    def variant(self, rel): return ''
    def mode_for(self, rel):
        """The picture setting of one file: --pictures, or the first --pictures-for that names it."""
        for rule in getattr(self.a, 'pictures_for', ()):
            pattern, mode = rule.rsplit('=', 1)
            if fnmatch.fnmatchcase(rel.lower(), pattern.lower()):
                return MODES.index(mode)
        return self.mode

    def finished(self, f, r): pass
    def report(self): return {}

    def convert(self, rel, data):
        """(kind of file, how it is stored, new bytes)."""
        ext = Path(rel).suffix.lower()
        if ext in PICTURES:
            inner, header = mv_open(data, self.g.key)
            if data[:5] == b'RPGMV' and header is None:
                return 'picture', 'original', data
            low = rel.lower()
            # Read by the launcher, or by the Essentials natives straight from the PNG.
            plain = '/titles' in low or low.startswith('icon/') or '/icon/' in low or \
                    (not self.g.www and '/tilesets/' in low) or Path(low).stem in self.g.decoded
            # JPEG decoders differ by a few levels, so no copy of one is the same picture everywhere. The name may say .png.
            mode = self.mode_for(rel)
            if inner[:3] == b'\xff\xd8\xff' and (plain or mode == 0):
                return 'picture', 'original', data
            w, h = C.c_int32(), C.c_int32()
            if not lib().hp_probe(inner, C.c_uint64(len(inner)), C.byref(w), C.byref(h)) or w.value * h.value > 1 << 26:
                return 'picture', 'original', data
            full = self.a.full_size or MODES[mode] in ('balanced', 'lossless')
            stored = (0, 0) if full else self.g.stored_size(rel, w.value, h.value)
            made = picture(inner, 0 if plain else mode, not plain, stored, self.g.shown, self.g.drawn(rel))
            if not made or made[1].kind == 0:
                return 'picture', 'original', data
            out, r = made
            how = KINDS[r.kind] + (' at Vita size' if r.storedW < r.width else '')
            return 'picture', how, mv_close(out, header, self.g.key)
        if ext in SOUNDS:
            if self.a.sound == 'small':
                inner, header = mv_open(data, self.g.key)
                out = smaller_ogg(inner) if inner[:4] == b'OggS' else None
                if out:
                    return 'sound', 'Vorbis at 96 kbit/s', mv_close(out, header, self.g.key)
            return 'sound', 'original', data
        kind = {'.wav': 'sound', '.mp3': 'sound', '.mid': 'sound', '.wma': 'sound', '.m4a': 'sound', '.webm': 'video', '.mp4': 'video',
                '.ogv': 'video', '.json': 'data', '.rvdata2': 'data', '.rxdata': 'data', '.rvdata': 'data', '.js': 'data', '.txt': 'data',
                '.ttf': 'fonts', '.otf': 'fonts', '.exe': 'Windows files', '.dll': 'Windows files'}.get(ext, 'other')
        return kind, 'original', data

    def sources(self):
        """Every file: (relative path, size, None) or, inside an RGSS archive, (path, size, (archive, raw name, offset, key))."""
        files, archives = [], []
        for d, dirs, names in os.walk(self.g.root):
            dirs.sort()
            for n in sorted(names):
                p = Path(d, n)
                if p.is_symlink() or not p.is_file():
                    continue
                files.append((p.relative_to(self.g.root).as_posix(), p.stat().st_size, None))
        have = {f[0].lower() for f in files}
        # Linux can hold Tilesets.rxdata next to tilesets.rxdata; Windows and the Vita have one file for both: the newest.
        newest = {}
        for f in files:
            low, when = f[0].lower(), (self.g.root / f[0]).stat().st_mtime_ns
            if low not in newest or when > newest[low][1]:
                newest[low] = f[0], when
        keep, drop = [], []
        for f in files:
            why = self.g.dropped(f[0], have) or ('older file of the same name' if newest[f[0].lower()][0] != f[0] else None)
            (drop if why else keep).append((*f, why) if why else f)
        out = []
        for f in keep:
            if not self.g.www and re.search(r'\.rgss(ad|2a|3a)$', f[0], re.I):
                version, members = rgss_members(self.g.root / f[0])
                archives.append((f[0], version, members))
                out += [(raw.decode('utf-8', 'surrogateescape').replace('\\', '/'), n, (f[0], raw, off, key)) for raw, off, n, key in members]
            else:
                out.append(f)
        return out, archives, drop

    def read(self, f):
        rel, size, inside = f
        if inside is None:
            return (self.g.root / rel).read_bytes()
        with (self.g.root / inside[0]).open('rb') as h:
            h.seek(inside[2])
            data = h.read(size)
        if len(data) != size:
            raise ValueError(f'{inside[0]}: {rel} is cut off')
        return rgss_crypt(data, inside[3])


def mb(n):
    return f'{n / 1e6:,.1f} MB'


def card(sizes, cluster=65536):
    return sum((s + cluster - 1) // cluster * cluster for s in sizes)


def estimate(p, count):
    files, archives, drop = p.sources()
    rng = random.Random(1)
    groups = collections.defaultdict(list)
    for f in files:
        ext = Path(f[0]).suffix.lower()
        groups['picture' if ext in PICTURES else 'sound' if ext in SOUNDS else 'rest'].append(f)
    before = after = 0
    for name, g in groups.items():
        total = sum(f[1] for f in g)
        ratio = 1.0
        if name != 'rest' and total:
            pick = rng.choices(g, [f[1] for f in g], k=min(count, 4 * len(g)))   # by size: the mean ratio is unbiased
            cache = {}
            def one(f):
                data = p.read(f)
                return len(p.convert(f[0], data)[2]) / max(1, len(data))
            with ThreadPoolExecutor(p.a.jobs) as pool:
                for f, r in zip(uniq := list({f[0]: f for f in pick}.values()), pool.map(one, uniq)):
                    cache[f[0]] = r
            v = [cache[f[0]] for f in pick]
            ratio = sum(v) / len(v)
        print(f'{name:10} {mb(total):>14} -> {mb(total * ratio):>14}  ({100 * ratio:.0f}%)')
        before += total
        after += total * ratio
    dropped = sum(f[1] for f in drop)
    print(f'never read {mb(dropped):>14} -> {mb(0):>14}\ntotal      {mb(before + dropped):>14} -> {mb(after):>14}  (equal files counted separately)')


def list_of(copy):
    return copy.with_name(copy.name + '.files.json')


class Earlier:
    """A finished copy of the same game with its list (--list): files whose settings did not change are taken from it."""
    def __init__(self, copy, root):
        self.copy = copy
        try:
            d = json.loads(list_of(copy).read_text('utf-8', 'surrogateescape'))
        except (OSError, ValueError):
            sys.exit(f'{list_of(copy)} is needed for --from: it is written by --list')
        if d['source'] != str(root):
            sys.exit(f"{copy} was made from {d['source']}, not from this folder")
        self.rows, self.loads, self.archives = {r['id']: r for r in d['files']}, None, {}
        for q in copy.rglob('hardrpg.pak'):
            rows, load = container_read(q.parent)
            self.loads = (q.parent.relative_to(copy).as_posix() + '/').replace('./', ''), rows, load

    def read(self, f):
        rel, _, inside = f
        if inside:
            if inside[0] not in self.archives:
                byname = collections.defaultdict(list)
                for m in rgss_members(self.copy / inside[0])[1]:
                    byname[m[0]].append(m)
                self.archives[inside[0]] = byname      # only when complete: other threads look here
            for _, off, n, key in self.archives[inside[0]][inside[1]]:
                with (self.copy / inside[0]).open('rb') as h:
                    h.seek(off)
                    data = rgss_crypt(h.read(n), key)
                if hashlib.sha256(data).hexdigest() == self.rows[f'{inside[0]}|{inside[2]}|{rel}']['sha']:
                    break
            return data
        if (self.copy / rel).is_file():
            return (self.copy / rel).read_bytes()
        prefix, rows, load = self.loads
        return load(rows[fnv(rel[len(prefix):])])


def pack(p, target):
    g, a = p.g, p.a
    if target.exists():
        sys.exit(f'{target} already exists: choose a new folder')
    root = g.root.resolve()
    if root in target.resolve().parents or target.resolve() == root:
        sys.exit('The new folder must be outside the game folder')
    work = target.with_name(target.name + '.packing')
    settings = {'version': VERSION, 'game': str(root), 'pictures': a.pictures, 'sound': a.sound, 'full_size': a.full_size,
                **{k: getattr(a, k) for k in ('keep_audio', 'movies', 'maps', 'original', 'keep', 'leave_out', 'no_saves', 'pictures_for', 'loose_files') if getattr(a, k, '')}}
    state, journal = work / 'state', work / 'state/done.jsonl'
    if work.exists():
        try:
            same = json.loads((state / 'settings.json').read_text()) == settings
        except (OSError, ValueError):
            same = False
        if not same:
            sys.exit(f'{work} belongs to a different run: remove it or choose another name')
    (state / 'files').mkdir(parents=True, exist_ok=True)
    (state / 'settings.json').write_text(json.dumps(settings))
    files, archives, drop = p.sources()
    total = sum(f[1] for f in files) + sum(f[1] for f in drop)
    free = shutil.disk_usage(work).free
    if free < total * 2:
        print(f'Note: up to {mb(total * 2)} of working space may be needed, {mb(free)} are free')

    done = {}
    if journal.exists():
        for line in journal.read_text().splitlines():
            try:
                r = json.loads(line)
            except ValueError:
                continue   # the line being written when it was stopped
            made = state / 'files' / r['name']
            if r['same'] or (made.exists() and made.stat().st_size == r['size']):
                done[r['id']] = r
        print(f'Going on: {len(done)} of {len(files)} files were already done')

    earlier = Earlier(a.start_from.absolute(), g.root) if getattr(a, 'start_from', None) else None
    again = [x.lower() for x in getattr(a, 'again', ())]
    ident = lambda f: f[0] if f[2] is None else f'{f[2][0]}|{f[2][2]}|{f[0]}'
    made_by_content, reused, tinted = {}, [], []

    def one(f):
        fid = ident(f)
        src = g.root / (f[0] if f[2] is None else f[2][0])
        stamp = src.stat().st_mtime_ns
        old = done.get(fid)
        if old and old['stamp'] == stamp and old['before'] == f[1]:
            return old, False
        mode = MODES[p.mode_for(f[0])] if Path(f[0]).suffix.lower() in PICTURES else a.sound if Path(f[0]).suffix.lower() in SOUNDS else ''
        if earlier and not any(fnmatch.fnmatchcase(f[0].lower(), x) for x in again):
            r = earlier.rows.get(fid)
            if r and (r['stamp'], r['before'], r['mode']) == (stamp, f[1], mode):
                if not r['same']:
                    data = earlier.read(f)
                    if hashlib.sha256(data).hexdigest() != r['sha']:
                        raise ValueError(f'{f[0]} is damaged in {earlier.copy}')
                if not r['same'] and getattr(a, 'recheck', False) and r['kind'] == 'picture' and tint(mv_open(p.read(f), g.key)[0], mv_open(data, g.key)[0]) > TINT:
                    tinted.append(fid)
                    r = None
                elif not r['same']:
                    dst = state / 'files' / r['name']
                    tmp = dst.with_name(f"{r['name']}.{os.getpid()}.{hash(fid) & 0xffffff:x}.tmp")
                    tmp.write_bytes(data)
                    tmp.replace(dst)
                if r:
                    reused.append(fid)
                    return r, True
        big = f[2] is None and f[1] > 256 << 20
        if big:   # not a picture or music: never in memory as a whole
            h = hashlib.sha256()
            with src.open('rb') as s:
                while b := s.read(1 << 22):
                    h.update(b)
            r = {'kind': 'other', 'how': 'original', 'same': True, 'sha': h.hexdigest(), 'size': f[1], 'name': ''}
        else:
            data = p.read(f)
            sha = hashlib.sha256(data).hexdigest()
            # The same bytes under a name with other rules may be stored in another way.
            key = sha + '|' + Path(f[0]).suffix.lower() + '|' + os.path.dirname(f[0]) + '|' + p.variant(f[0]) + '|' + mode
            r = made_by_content.get(key)
            if r is None:
                kind, how, out = p.convert(f[0], data)
                same = out == data
                name = hashlib.sha256(out).hexdigest()
                if not same:
                    dst = state / 'files' / name
                    tmp = dst.with_name(f'{name}.{os.getpid()}.{hash(fid) & 0xffffff:x}.tmp')
                    tmp.write_bytes(out)
                    tmp.replace(dst)
                r = {'kind': kind, 'how': how, 'same': same, 'sha': name, 'size': len(out), 'name': '' if same else name}
                made_by_content[key] = r
        return {**r, 'id': fid, 'before': f[1], 'stamp': stamp, 'mode': mode}, True

    t0 = last = time.time()
    results, read = {}, 0
    with journal.open('a') as log, ThreadPoolExecutor(a.jobs) as pool:
        for f, (r, new) in zip(files, pool.map(one, files)):
            results[ident(f)] = r
            p.finished(f, r)
            read += f[1]
            if new:
                log.write(json.dumps(r) + '\n')
                log.flush()
            if time.time() - last > 5:
                last = time.time()
                print(f'  {100 * read / max(1, total):.0f}%  {mb(read)}', flush=True)
    seconds = time.time() - t0

    def content(f):
        r = results[ident(f)]
        return p.read(f) if r['same'] else (state / 'files' / r['name']).read_bytes()

    out = work / 'game'
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir()
    loose = [f for f in files if f[2] is None and not g.in_container(f[0])]
    inside = [f for f in files if f[2] is None and g.in_container(f[0])]
    for f in loose:
        dst = out / f[0]
        dst.parent.mkdir(parents=True, exist_ok=True)
        r = results[ident(f)]
        shutil.copyfile(g.root / f[0] if r['same'] else state / 'files' / r['name'], dst)
        shutil.copystat(g.root / f[0], dst)
    home = out / g.prefix
    if inside:
        byrel = {f[0][len(g.prefix):]: f for f in inside}
        container_write(home, sorted(byrel), lambda rel: content(byrel[rel]), g.raw_in_container)
    for path, version, members in archives:
        items = {(f[2][1], f[2][2]): f for f in files if f[2] and f[2][0] == path}
        (out / path).parent.mkdir(parents=True, exist_ok=True)
        rgss_write(out / path, version, [(raw, items[raw, off]) for raw, off, n, key in members], content)
    if inside:
        near = lambda path: path.startswith(g.prefix)
        container_sizes(home, {rel: f[1] for rel, f in byrel.items()},
                        {**{f[0][len(g.prefix):]: (results[ident(f)]['size'], f[1]) for f in loose if near(f[0])},
                         **{path[len(g.prefix):]: ((out / path).stat().st_size, (g.root / path).stat().st_size) for path, _, _ in archives if near(path)}})

    # Read the finished copy back: every file must hold what was made of it.
    bad = []
    def check(what, data, f):
        if hashlib.sha256(data).hexdigest() != results[ident(f)]['sha']:
            bad.append(what)
    for f in loose:
        if results[ident(f)]['size'] <= 256 << 20:
            check(f[0], (out / f[0]).read_bytes(), f)
        elif (out / f[0]).stat().st_size != f[1]:
            bad.append(f[0])
    if inside:
        rows, load = container_read(home)
        was, near = container_sizes_read(home)
        for rel, f in byrel.items():
            check(f[0], load(rows[fnv(rel)]), f)
            if was[fnv(rel)] != f[1]:
                bad.append(f[0])
    for path, version, members in archives:
        items = {(f[2][1], f[2][2]): f for f in files if f[2] and f[2][0] == path}
        v, new = rgss_members(out / path)
        if [m[0] for m in new] != [m[0] for m in members]:
            bad.append(path)
        with (out / path).open('rb') as h:
            for (raw, off, n, key), (_, noff, nn, nkey) in zip(members, new):
                h.seek(noff)
                check(f'{path}: {raw!r}', rgss_crypt(h.read(nn), nkey), items[raw, off])
    if bad:
        sys.exit(f'{len(bad)} files did not come out right, nothing was finished: {bad[:5]}')

    after = [q.stat().st_size for q in out.rglob('*') if q.is_file()]
    before = [q.stat().st_size for q in g.root.rglob('*') if q.is_file()]
    by = collections.defaultdict(lambda: [0, 0, 0])
    for f in files:
        r = results[ident(f)]
        for k in ((r['kind'], ''), (r['kind'], r['how'])):
            by[k][0] += 1; by[k][1] += f[1]; by[k][2] += r['size']
    gone = collections.Counter()
    for f in drop:
        gone[f[3]] += f[1]
    report = {'settings': {**settings, 'game': g.root.name}, 'engine': g.engine, 'screen': g.screen, 'seconds': round(seconds, 1),
              'before': sum(before), 'after': sum(after), 'files_before': len(before), 'files_after': len(after),
              'card_before_64k': card(before), 'card_after_64k': card(after),
              'kinds': [{'kind': k, 'how': h, 'files': v[0], 'before': v[1], 'after': v[2]} for (k, h), v in sorted(by.items())],
              'left_out': dict(gone), 'left_out_files': [f[0] for f in drop], **p.report()}
    (home / 'hardrpg-packed.json').write_text(json.dumps(report, indent=1, ensure_ascii=False, default=str), 'utf-8', 'replace')
    if getattr(a, 'list', False):
        list_of(target).write_text(json.dumps({'source': str(g.root), 'settings': settings, 'files': list(results.values())}, indent=0, ensure_ascii=False), 'utf-8', 'surrogateescape')
    out.rename(target)
    shutil.rmtree(work)

    print(f'\n{g.root.name}: {g.engine}' + (f', screen {g.screen[0]}x{g.screen[1]}' if g.screen else ''))
    for (k, h), v in sorted(by.items()):
        print(f'  {"  " + h if h else k:34} {v[0]:7} files {mb(v[1]):>12} -> {mb(v[2]):>12}')
    if reused:
        print(f'  {len(reused)} of {len(files)} files as in the earlier copy' + (f'; {len(tinted)} packed again for their colour' if tinted else ''))
    for why, n in gone.items():
        print(f'  left out: {why:24} {"":13} {mb(n):>12}')
    print(f'  size        {mb(sum(before))} -> {mb(sum(after))}  ({100 * sum(after) / max(1, sum(before)):.0f}%)')
    print(f'  on the card {mb(card(before))} -> {mb(card(after))}  (64 KB clusters, {len(before)} -> {len(after)} files)')
    print(f'  {seconds:.0f} s; every file read back and checked; the original was not changed')


def identify(d):
    """'game', a reason why it cannot be packed, or None when the folder says nothing by itself. As in web/find.js."""
    def look(d):
        files, dirs = {}, {}
        try:
            for x in sorted(d.iterdir()):
                (dirs if x.is_dir() else files)[x.name.lower()] = x
        except OSError:
            pass
        return files, dirs
    files, dirs = look(d)
    www = look(dirs['www']) if 'www' in dirs else ({}, {})
    if any(n in f for f in (files, www[0]) for n in ('hardrpg.pak', 'hardrpg-packed.json')):
        return 'already packed for HardRPG'
    for f, s in (www, (files, dirs)):
        if 'index.html' not in f:
            continue
        if 'js' in s and 'data' in s:
            return 'game'
        part = look(s['js'] if 'js' in s else s['data'])[0] if 'js' in s or 'data' in s else {}
        if any(n in part for n in ('rpg_core.js', 'rmmz_core.js', 'system.json')):
            return f"not complete: the {'data' if 'js' in s else 'js'} folder is missing"
    data = look(dirs['data']) if 'data' in dirs else ({}, {})
    if 'rpg_rt.ldb' in files:
        return 'RPG Maker 2000 or 2003, which cannot be packed'
    if any(n.endswith('.wolf') for n in (*files, *data[0])) or 'basicdata' in data[1]:
        return 'WOLF RPG Editor, which cannot be packed'
    has = any(re.search(r'\.rgss(ad|2a|3a)$', n) for n in files) or any(re.search(r'\.r[xv]data2?$', n) for n in data[0])
    for n in files:
        if n.endswith('.ini'):
            t = files[n].read_bytes()[:4096].replace(b'\0', b'').lower()
            if b'[game]' in t and (b'rgss' in t or b'scripts=' in t) or n == 'game.ini' and has:
                return 'game' if has else 'not complete: the game data is missing'
    if 'renpy' in dirs:
        return 'Ren’Py, which cannot be packed'
    if any(n.endswith('.xp3') for n in files):
        return 'Kirikiri, which cannot be packed'
    if 'unityplayer.dll' in files:
        return 'Unity, which cannot be packed'
    if 'resources' in dirs and 'app.asar' in look(dirs['resources'])[0]:
        return 'not possible: its files are inside resources/app.asar'
    return 'not possible: its files are inside package.nw' if 'package.nw' in files else None


def find_games(d, depth=0):
    """([game folders], [(folder, why not)]); a folder with nothing in it is named when its neighbours hold games."""
    what = identify(d)
    if what == 'game':
        return [d], []
    if what:
        return [], [(d, what)]
    games, others, empty = [], [], []
    nothing = 'no RPG Maker XP, VX, VX Ace, MV or MZ game in it'
    if depth < 4:
        try:
            subs = sorted((x for x in d.iterdir() if x.is_dir()), key=lambda x: x.name.lower())
        except OSError:
            subs = []
        for x in subs:
            if x.name.lower() in ('hardrpg packed', 'node_modules') or x.name.startswith('.'):
                continue
            g, o = find_games(x, depth + 1)
            games += g
            others += o
            if not g and not o:
                empty.append((x, nothing))
    if games or others:
        others += empty
    elif not depth:
        others = [(d, nothing)]
    return games, others


def pack_many(a):
    out, folders = a.game.absolute(), a.folders
    games, others = [], []
    for f in folders:
        if not f.is_dir():
            others.append((f, 'not a folder'))
            continue
        g, o = find_games(f.absolute())
        games += [x for x in g if x not in games]
        others += o
    for g in games:
        if g.resolve() == out.resolve() or g.resolve() in out.resolve().parents:
            sys.exit(f'{out} is inside the game {g}: choose a folder outside the games')
    print(f'{len(games)} games found' + (f', {len(others)} folders left out:' if others else ''))
    for f, why in others:
        print(f'  {f}: {why}')
    out.mkdir(parents=True, exist_ok=True)
    rows, used = [], set()
    for i, g in enumerate(games, 1):
        name, n = g.name, 1
        while name.lower() in used:
            n += 1
            name = f'{g.name} {n}'
        used.add(name.lower())
        target = out / name
        print(f'\n[{i}/{len(games)}] {g}', flush=True)
        made = [q for q in (target / 'hardrpg-packed.json', *target.glob('*/hardrpg-packed.json'), *target.glob('*/*/hardrpg-packed.json')) if q.is_file()]
        old = None
        if target.exists():
            if not made or not a.replace:
                rows.append((name, 'skipped', 'a packed copy is already there' if made else 'a folder with this name is there, and is not a packed copy'))
                print('  skipped: ' + rows[-1][2])
                continue
            old = out / f'{name}.old'      # the copy that was there is only given up for a finished one
            if old.exists():
                rows.append((name, 'failed', f'{old.name} is in the way'))
                continue
            target.rename(old)
        work = target.with_name(name + '.packing')
        begun = work.exists()
        try:
            pack(Packer(Game(g), a), target)
            report = json.loads(next(target.rglob('hardrpg-packed.json')).read_text('utf-8'))
            rows.append((name, 'done', f"{mb(report['before'])} -> {mb(report['after'])}"))
        except KeyboardInterrupt:
            raise
        except (Exception, SystemExit) as e:
            rows.append((name, 'failed', str(e) or type(e).__name__))
            print(f'  failed: {rows[-1][2]}')
            if isinstance(e, OSError) and e.errno in (errno.ENOSPC, errno.EDQUOT):
                rows += [(x.name, 'waiting', 'not started') for x in games[i:]]
                print('The disk is full: free some space and run the same command again to go on.')
                break
            if not begun:
                shutil.rmtree(work, ignore_errors=True)
        finally:
            if old and target.exists():
                shutil.rmtree(old)
            elif old:
                old.rename(target)
    print('\n' + '\n'.join(f'{state:8} {name}: {text}' for name, state, text in rows))
    if any(r[1] in ('failed', 'waiting') for r in rows):
        sys.exit(1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('game', type=Path)
    ap.add_argument('folders', type=Path, nargs='*', metavar='NEW_FOLDER')
    ap.add_argument('--many', action='store_true')
    ap.add_argument('--replace', action='store_true')
    ap.add_argument('--pictures', choices=MODES, default='balanced')
    ap.add_argument('--sound', choices=['keep', 'small'], default='keep')
    ap.add_argument('--full-size', action='store_true')
    ap.add_argument('--leave-out', action='append', default=[], metavar='PATTERN', help="files to leave out, such as 'www/mods/*'; may be given more than once")
    ap.add_argument('--pictures-for', action='append', default=[], metavar='PATTERN=SETTING', help="another setting for some pictures, such as '*battlebacks*=lossless'")
    ap.add_argument('--list', action='store_true', help='also write NEW_FOLDER.files.json: how each file was stored')
    ap.add_argument('--from', dest='start_from', type=Path, metavar='COPY', help='an earlier copy made with --list: only files whose setting changed are packed again')
    ap.add_argument('--again', action='append', default=[], metavar='PATTERN', help='with --from: pack these again in any case')
    ap.add_argument('--recheck', action='store_true', help='with --from: pack pictures again whose colour is off as a whole')
    ap.add_argument('--no-saves', action='store_true', help='leave out saved games lying in the game folder')
    ap.add_argument('--loose-files', action='store_true', help='for HardRPG 0.8 test builds that read only pictures and data of MV and MZ games from the container')
    ap.add_argument('--estimate', type=int, metavar='N')
    ap.add_argument('--jobs', type=int, default=4)
    a = ap.parse_args()
    if a.pictures == 'lossless':
        a.full_size = True
    if not a.many and not a.game.is_dir():
        sys.exit(f'{a.game} is not a folder')
    if any(x.rpartition('=')[2] not in MODES or '=' not in x for x in a.pictures_for):
        ap.error('--pictures-for PATTERN=SETTING, with one of ' + ', '.join(MODES))
    if a.sound == 'small' and not shutil.which('ffmpeg'):
        sys.exit('--sound small needs ffmpeg')
    Game.few_files = not a.loose_files
    if a.many:
        if not a.folders:
            ap.error('--many OUT_FOLDER needs at least one folder with games')
        return pack_many(a)
    if len(a.folders) > 1:
        ap.error('one game and one new folder, or --many')
    g = Game(a.game.absolute())
    g.leave_out, g.no_saves = a.leave_out, a.no_saves
    p = Packer(g, a)
    if a.estimate:
        estimate(p, a.estimate)
    elif not a.folders:
        ap.error('NEW_FOLDER is needed (or --estimate N)')
    else:
        pack(p, a.folders[0].absolute())


if __name__ == '__main__':
    main()

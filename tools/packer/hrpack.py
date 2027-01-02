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
  --sound    auto      matches --pictures: lossless keeps audio, balanced/small compress OGG/WAV/MP3 (default)
             keep      sound stays as it is
             balanced  OGG/WAV/MP3 encoded to Vita-tuned Vorbis (~112 kbps music / ~96 kbps SFX, <=44.1 kHz, mono-folded)
             small     smaller Vorbis (~88 kbps music / ~64 kbps SFX, <=44.1 kHz, mono-folded)
  --key      HEX32     optional 32-hex MV/MZ encryption key when System.json is missing or encrypted
  --many               one game after the other; a game that fails does not stop the rest, a copy that is already
                       there is skipped (--replace packs it again), a full disk stops, and the same command goes on
  --full-size          do not store large MV/MZ pictures at the size the Vita shows

Needs Python 3.9+, tools/packer/build.sh once (libwebp, libzstd, libvorbis), and the zstandard module.
Copyright (C) 2026 Asukate - GNU General Public License v3."""
import argparse, collections, ctypes as C, errno, fnmatch, functools, hashlib, json, math, os, random, re, shutil, struct, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import engines_extra as E
import map_manifest as M

VERSION = 1  # Settings format
PACKER_VERSION = '1.1.0'
PICTURES = {'.png', '.png_', '.rpgmvp', '.jpg', '.jpeg', '.bmp', '.webp'}
SOUNDS = {'.ogg', '.ogg_', '.rpgmvo', '.wav', '.mp3', '.mp3_'}
ALL_SOUNDS = SOUNDS | {'.mid', '.midi', '.wma', '.m4a', '.m4a_', '.rpgmvm'}
# Opened by other libraries than the runtimes' own file layer: these need a real file.
VIDEOS = {'.webm', '.mp4', '.ogv', '.avi', '.wmv', '.mpg', '.mpeg', '.mkv', '.mov', '.m4v'}
BY_PATH = {'.ttf', '.otf', '.ttc', '.woff', '.woff2'} | VIDEOS
BIG = 256 << 20
MODES = ['lossless', 'same', 'fast', 'small', 'balanced']
SPEEDS = {'standard': 0, 'fast': 1, 'max': 2}
SPEED_ZSTD = {0: 11, 1: 5, 2: 19}
KINDS = ['original', 'lossless WebP', '16-bit', 'GPU blocks', 'lossy WebP']
# The PC player of an MV/MZ game, next to index.html or one folder above www.
PLAYER = re.compile(r'(nw(_elf)?\.dll|node\.dll|ffmpeg(sumo)?\.dll|lib(egl|glesv2)\.dll|d3dcompiler_\d+\.dll|vk_swiftshader.*|vulkan-1\.dll|dxcompiler\.dll|dxil\.dll|'
                    r'(resources|nw_\w+)\.pak|icudtl\.dat|natives_blob\.bin|(v8_context_)?snapshot(_blob)?\.bin|v8_context_snapshot\.bin|'
                    r'notification_helper\.exe|credits\.html|debug\.log|pdf\.dll|libexif\.dll|natives_blob\.bin|chromedriver\.exe|nwjc\.exe|payload\.exe)$', re.I)
PLAYER_DIRS = {'locales', 'swiftshader', 'pnacl'}
SHEETS = ('tilesets', 'autotiles', 'characters', 'system', 'animations', 'sv_actors', 'faces', 'face', 'icons', 'iconset',
          'windowskins', 'enemies', 'sv_enemies', 'battlers', 'sheet')
READ = ('characters', 'system', 'face', 'icon', 'windowskins')
RGSS_DRAWN = frozenset({'pictures', 'battlebacks1', 'battlebacks2', 'battlebacks', 'battlers'})
RGSS_CG_DIRS = frozenset({'pictures', 'parallaxes', 'battlebacks1', 'battlebacks2', 'battlebacks', 'panoramas', 'fogs', 'picture'})


class Options(C.Structure):
    _fields_ = [(n, C.c_int32) for n in ('mode', 'webp', 'storedW', 'storedH')] + \
               [(n, C.c_float) for n in ('shown', 'minPsnr', 'minSsim')] + [('drawn', C.c_int32), ('speed', C.c_int32)]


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
        LIB.hp_audio.argtypes = [C.c_char_p, C.c_uint32, C.c_int32, C.c_int32, C.POINTER(C.c_void_p)]
        LIB.hp_audio.restype = C.c_uint32
    return LIB


def audio_convert(data, mode, is_sfx=False):
    """Compresses OGG/WAV/MP3 via native C++ hp_audio (encode.so). Returns new Ogg Vorbis bytes or None."""
    if not data or mode == 0 or len(data) > 0x7fffffff:
        return None
    out_p = C.c_void_p()
    n = lib().hp_audio(data, len(data), int(mode), int(bool(is_sfx)), C.byref(out_p))
    if not n:
        return None
    out = C.string_at(out_p, n)
    lib().hp_free(out_p)
    return out


# ---- Phase 1 offline optimizations (identical rules in web/formats.js and web/rules.js) ------------------------------
_MAP_DATA_RE = re.compile(r'^map(\d+)\.')


def container_sort_key(rel):
    """Physical order in hardrpg.p00: boot/core data first, then HUD/UI/SE, maps in order, scene art, streaming BGM last."""
    low = rel.lower()
    if low.startswith('js/'):
        rank = (0, 0, 0)
    elif low.startswith('data/'):
        name = low[5:]
        m = _MAP_DATA_RE.match(name)
        if m:
            rank = (2, int(m.group(1)), 0)
        elif name.startswith(('system', 'scripts', 'mapinfos')):
            rank = (0, 1, 0)
        else:
            rank = (0, 2, 0)
    elif low.startswith(('img/system/', 'graphics/system/', 'graphics/windowskins/', 'graphics/icons/')):
        rank = (1, 0, 0)
    elif low.startswith(('img/faces/', 'graphics/faces/')):
        rank = (1, 1, 0)
    elif low.startswith(('img/characters/', 'graphics/characters/')):
        rank = (1, 2, 0)
    elif low.startswith(('img/tilesets/', 'graphics/tilesets/', 'graphics/autotiles/')):
        rank = (1, 3, 0)
    elif low.startswith('audio/se/'):
        rank = (1, 4, 0)
    elif low.startswith(('img/', 'graphics/')):
        rank = (3, 0, 0)
    elif low.startswith('audio/me/'):
        rank = (4, 0, 0)
    elif low.startswith('audio/bgs/'):
        rank = (4, 1, 0)
    elif low.startswith('audio/bgm/'):
        rank = (4, 2, 0)
    elif low.startswith('audio/'):
        rank = (4, 3, 0)
    else:
        rank = (3, 1, 0)
    return (rank, rel.encode('utf-8'))


def minify_json(data):
    """Pure lexical whitespace removal outside JSON strings. Preserves numbers, key order, escapes, and BOM verbatim."""
    if not data or len(data) > BIG:
        return None
    start = 3 if data.startswith(b'\xef\xbb\xbf') else 0
    try:
        json.loads(data[start:].decode('utf-8'))
    except (UnicodeDecodeError, ValueError):
        return None
    out = bytearray()
    if start:
        out.extend(data[:3])
    in_str = False
    esc = False
    mv = memoryview(data)
    n = len(data)
    i = start
    run_start = start
    while i < n:
        c = mv[i]
        if in_str:
            if esc:
                esc = False
            elif c == 92:
                esc = True
            elif c == 34:
                in_str = False
            i += 1
        elif c == 34:
            in_str = True
            i += 1
        elif c in (32, 9, 10, 13):
            if i > run_start:
                out.extend(mv[run_start:i])
            i += 1
            while i < n and mv[i] in (32, 9, 10, 13):
                i += 1
            run_start = i
        else:
            i += 1
    if in_str:
        return None
    if run_start < n:
        out.extend(mv[run_start:n])
    return bytes(out) if len(out) < len(data) else None


FONT_DROP_ALWAYS = frozenset({
    b'DSIG', b'FFTM', b'PfEd', b'EBDT', b'EBLC', b'EBSC', b'CBDT', b'CBLC',
    b'bdat', b'bloc', b'sbix', b'mort', b'morx', b'meta',
})
FONT_DROP_HINT = frozenset({
    b'fpgm', b'prep', b'cvt ', b'VDMX', b'hdmx', b'LTSH', b'PCLT', b'feat',
    b'JSTF', b'BASE', b'GDEF', b'GSUB', b'GPOS', b'vhea', b'vmtx', b'VORG', b'gasp',
})


def _sfnt_checksum(buf):
    pad = (-len(buf)) & 3
    if pad:
        buf = buf + b'\0' * pad
    total = 0
    for (w,) in struct.iter_unpack('>I', buf):
        total = (total + w) & 0xFFFFFFFF
    return total


def _cmap_used_glyphs(cmap, num_glyphs):
    """Collect glyph IDs reachable from all cmap subtables. Returns (used bytearray, all_supported)."""
    n = len(cmap)
    if n < 4:
        return None, False
    num_sub = struct.unpack_from('>H', cmap, 2)[0]
    if 4 + num_sub * 8 > n:
        return None, False
    used = bytearray(num_glyphs)
    used[0] = 1
    all_supported = True
    for i in range(num_sub):
        sub_off = struct.unpack_from('>I', cmap, 4 + i * 8 + 4)[0]
        if sub_off + 2 > n:
            return None, False
        fmt = struct.unpack_from('>H', cmap, sub_off)[0]
        if fmt == 0:
            if sub_off + 262 > n:
                return None, False
            for g in cmap[sub_off + 6:sub_off + 262]:
                if g < num_glyphs:
                    used[g] = 1
        elif fmt == 4:
            if sub_off + 14 > n:
                return None, False
            seg_x2 = struct.unpack_from('>H', cmap, sub_off + 6)[0]
            if seg_x2 & 1:
                return None, False
            seg_cnt = seg_x2 >> 1
            end_off = sub_off + 14
            start_off = end_off + seg_x2 + 2
            delta_off = start_off + seg_x2
            range_off = delta_off + seg_x2
            if range_off + seg_x2 > n:
                return None, False
            for s in range(seg_cnt):
                end_c = struct.unpack_from('>H', cmap, end_off + 2 * s)[0]
                start_c = struct.unpack_from('>H', cmap, start_off + 2 * s)[0]
                if start_c > end_c:
                    return None, False
                if start_c == 0xFFFF and end_c == 0xFFFF:
                    continue
                delta = struct.unpack_from('>H', cmap, delta_off + 2 * s)[0]
                ro = struct.unpack_from('>H', cmap, range_off + 2 * s)[0]
                if ro == 0:
                    for cp in range(start_c, end_c + 1):
                        g = (cp + delta) & 0xFFFF
                        if g < num_glyphs:
                            used[g] = 1
                else:
                    base = range_off + 2 * s + ro
                    if base + 2 * (end_c - start_c + 1) > n:
                        return None, False
                    for k in range(end_c - start_c + 1):
                        g = struct.unpack_from('>H', cmap, base + 2 * k)[0]
                        if g:
                            g = (g + delta) & 0xFFFF
                            if g < num_glyphs:
                                used[g] = 1
        elif fmt == 6:
            if sub_off + 10 > n:
                return None, False
            cnt = struct.unpack_from('>H', cmap, sub_off + 8)[0]
            if sub_off + 10 + 2 * cnt > n:
                return None, False
            for k in range(cnt):
                g = struct.unpack_from('>H', cmap, sub_off + 10 + 2 * k)[0]
                if g < num_glyphs:
                    used[g] = 1
        elif fmt == 12:
            if sub_off + 16 > n:
                return None, False
            ng = struct.unpack_from('>I', cmap, sub_off + 12)[0]
            if sub_off + 16 + 12 * ng > n:
                return None, False
            for k in range(ng):
                sc, ec, sg = struct.unpack_from('>3I', cmap, sub_off + 16 + 12 * k)
                if sc > ec:
                    return None, False
                end_g = min(num_glyphs, sg + (ec - sc) + 1)
                for g in range(sg, end_g):
                    used[g] = 1
        elif fmt == 13:
            if sub_off + 16 > n:
                return None, False
            ng = struct.unpack_from('>I', cmap, sub_off + 12)[0]
            if sub_off + 16 + 12 * ng > n:
                return None, False
            for k in range(ng):
                sc, ec, g = struct.unpack_from('>3I', cmap, sub_off + 16 + 12 * k)
                if sc > ec:
                    return None, False
                if g < num_glyphs:
                    used[g] = 1
        elif fmt == 14:
            if sub_off + 10 > n:
                return None, False
            nrec = struct.unpack_from('>I', cmap, sub_off + 6)[0]
            if sub_off + 10 + 11 * nrec > n:
                return None, False
            for k in range(nrec):
                nd_off = struct.unpack_from('>I', cmap, sub_off + 10 + 11 * k + 7)[0]
                if nd_off:
                    p = sub_off + nd_off
                    if p + 4 > n:
                        return None, False
                    nmap = struct.unpack_from('>I', cmap, p)[0]
                    if p + 4 + 5 * nmap > n:
                        return None, False
                    for m in range(nmap):
                        g = struct.unpack_from('>H', cmap, p + 4 + 5 * m + 3)[0]
                        if g < num_glyphs:
                            used[g] = 1
        else:
            all_supported = False
    return used, all_supported


def optimize_font(data, strip_hinting=False):
    """Losslessly strips unused SFNT tables (and for MV/MZ stb_truetype, per-glyph hinting + unmapped glyphs)."""
    n = len(data)
    if n < 12:
        return None
    sfnt, ntab = struct.unpack_from('>IH', data, 0)
    if sfnt not in (0x00010000, 0x74727565) or ntab < 4 or ntab > 256 or 12 + ntab * 16 > n:
        return None
    tables = {}
    for i in range(ntab):
        tag, _, off, length = struct.unpack_from('>4s3I', data, 12 + i * 16)
        if tag in tables or off + length > n:
            return None
        tables[tag] = data[off:off + length]
    for req in (b'head', b'hhea', b'maxp', b'cmap', b'loca', b'glyf'):
        if req not in tables:
            return None
    head, maxp = tables[b'head'], tables[b'maxp']
    if len(head) < 54 or len(maxp) < 6:
        return None
    num_glyphs = struct.unpack_from('>H', maxp, 4)[0]
    idx_fmt = struct.unpack_from('>h', head, 50)[0]
    if num_glyphs == 0 or idx_fmt not in (0, 1):
        return None

    drop = FONT_DROP_ALWAYS | (FONT_DROP_HINT if strip_hinting else frozenset())
    kept = {t: body for t, body in tables.items() if t not in drop}

    if strip_hinting:
        loca, glyf = kept[b'loca'], kept[b'glyf']
        if idx_fmt == 0:
            if len(loca) < (num_glyphs + 1) * 2:
                return None
            offs = [v * 2 for (v,) in struct.iter_unpack('>H', loca[:(num_glyphs + 1) * 2])]
        else:
            if len(loca) < (num_glyphs + 1) * 4:
                return None
            offs = [v for (v,) in struct.iter_unpack('>I', loca[:(num_glyphs + 1) * 4])]
        for i in range(num_glyphs):
            if offs[i] > offs[i + 1]:
                return None
        if offs[num_glyphs] > len(glyf):
            return None

        used, all_cmap = _cmap_used_glyphs(kept[b'cmap'], num_glyphs)
        if used is None:
            all_cmap = False
        if all_cmap:
            queue = [gid for gid in range(num_glyphs) if used[gid]]
            qi = 0
            while qi < len(queue):
                gid = queue[qi]
                qi += 1
                g0, g1 = offs[gid], offs[gid + 1]
                if g1 - g0 < 10:
                    continue
                if struct.unpack_from('>h', glyf, g0)[0] >= 0:
                    continue
                pos = g0 + 10
                while True:
                    if pos + 4 > g1:
                        return None
                    flags, cgid = struct.unpack_from('>HH', glyf, pos)
                    rec = 4 + (4 if (flags & 1) else 2) + (2 if (flags & 8) else 4 if (flags & 64) else 8 if (flags & 128) else 0)
                    if pos + rec > g1:
                        return None
                    if cgid < num_glyphs and not used[cgid]:
                        used[cgid] = 1
                        queue.append(cgid)
                    pos += rec
                    if not (flags & 0x0020):
                        break

        new_glyf = bytearray()
        new_offs = [0] * (num_glyphs + 1)
        for gid in range(num_glyphs):
            new_offs[gid] = len(new_glyf)
            g0, g1 = offs[gid], offs[gid + 1]
            if g0 == g1 or (all_cmap and not used[gid]):
                continue
            if g1 - g0 < 10:
                return None
            nc = struct.unpack_from('>h', glyf, g0)[0]
            if nc >= 0:
                end_pts_end = g0 + 10 + 2 * nc
                if end_pts_end + 2 > g1:
                    return None
                ilen = struct.unpack_from('>H', glyf, end_pts_end)[0]
                if end_pts_end + 2 + ilen > g1:
                    return None
                new_glyf.extend(glyf[g0:end_pts_end])
                new_glyf.extend(b'\x00\x00')
                new_glyf.extend(glyf[end_pts_end + 2 + ilen:g1])
            else:
                new_glyf.extend(glyf[g0:g0 + 10])
                pos = g0 + 10
                while True:
                    if pos + 4 > g1:
                        return None
                    flags, cgid = struct.unpack_from('>HH', glyf, pos)
                    rec = 4 + (4 if (flags & 1) else 2) + (2 if (flags & 8) else 4 if (flags & 64) else 8 if (flags & 128) else 0)
                    if pos + rec > g1:
                        return None
                    new_glyf.extend(struct.pack('>HH', flags & ~0x0100, cgid))
                    new_glyf.extend(glyf[pos + 4:pos + rec])
                    pos += rec
                    if not (flags & 0x0020):
                        break
            pad = (-len(new_glyf)) & 3
            if pad:
                new_glyf.extend(b'\x00' * pad)
        new_offs[num_glyphs] = len(new_glyf)

        new_idx_fmt = 0 if len(new_glyf) <= 0x1FFFC and (len(new_glyf) & 1) == 0 else 1
        if new_idx_fmt == 0:
            new_loca = struct.pack(f'>{num_glyphs + 1}H', *(o >> 1 for o in new_offs))
        else:
            new_loca = struct.pack(f'>{num_glyphs + 1}I', *new_offs)
        new_head = bytearray(head)
        struct.pack_into('>h', new_head, 50, new_idx_fmt)
        kept[b'head'] = bytes(new_head)
        kept[b'glyf'] = bytes(new_glyf)
        kept[b'loca'] = new_loca
        if len(maxp) >= 32 and struct.unpack_from('>I', maxp, 0)[0] == 0x00010000:
            new_maxp = bytearray(maxp)
            struct.pack_into('>7H', new_maxp, 14, 2, 0, 0, 0, 0, 0, 0)
            kept[b'maxp'] = bytes(new_maxp)

    # Zero head.checkSumAdjustment before checksumming.
    hmut = bytearray(kept[b'head'])
    hmut[8:12] = b'\x00\x00\x00\x00'
    kept[b'head'] = bytes(hmut)

    tags = sorted(kept)
    k = len(tags)
    sr, es = 1, 0
    while sr * 2 <= k:
        sr *= 2
        es += 1
    out = bytearray(struct.pack('>I4H', sfnt, k, sr * 16, es, (k - sr) * 16))
    body_off = 12 + k * 16
    head_file_off = 0
    bodies = []
    for tag in tags:
        body = kept[tag]
        csum = _sfnt_checksum(body)
        out.extend(struct.pack('>4s3I', tag, csum, body_off, len(body)))
        if tag == b'head':
            head_file_off = body_off
        pad = (-len(body)) & 3
        padded = body + (b'\x00' * pad if pad else b'')
        bodies.append(padded)
        body_off += len(padded)
    for b in bodies:
        out.extend(b)
    adj = (0xB1B0AFBA - _sfnt_checksum(bytes(out))) & 0xFFFFFFFF
    struct.pack_into('>I', out, head_file_off + 8, adj)
    return bytes(out) if len(out) + 4096 <= n else None


def rgss_crypt(data, key):
    buf = C.create_string_buffer(bytes(data), len(data))
    lib().hp_rgss(buf, len(data), key & 0xffffffff)
    return buf.raw


def picture(data, mode, webp=True, stored=(0, 0), shown=1.0, drawn=False, speed=0):
    """(new bytes, Result) or None for something that is not a still picture."""
    r = Result()
    o = Options(mode, int(webp), *stored, shown, 33.0, 0.85, int(drawn), int(speed))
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


def mv_key(www, override_hex=None):
    if override_hex:
        h = override_hex.strip().replace(' ', '')
        if not re.fullmatch(r'[0-9a-fA-F]{32}', h):
            raise ValueError('--key must be 32 hexadecimal characters')
        return bytes.fromhex(h)
    try:
        text = (www / 'data/System.json').read_text('utf-8-sig', 'replace')
    except OSError:
        return None
    m = re.search(r'"encryptionKey"\s*:\s*"([0-9a-fA-F]{32})"', text)
    return bytes.fromhex(m[1]) if m else None


def mv_key_matches(sample: bytes, key: bytes) -> bool:
    """Checks that XORing bytes 16..31 of an RPGMV-header file yields a valid image or Ogg/MP3/M4A header."""
    if sample[:5] != b'RPGMV' or len(sample) < 32:
        return False
    dec = bytes(a ^ b for a, b in zip(sample[16:32], key))
    return (dec[:8] == b'\x89PNG\r\n\x1a\n' or dec[:3] == b'\xff\xd8\xff' or
            (dec[:4] == b'RIFF' and dec[8:12] == b'WEBP') or dec[:4] == b'OggS' or
            dec[:3] == b'ID3' or dec[4:8] == b'ftyp')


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


def container_write(folder, files, load, raw=lambda rel: False, zstd_level=11):
    """files: [relative path]; load(path) -> bytes; raw(path): keep it uncompressed. Writes hardrpg.pak and hardrpg.pNN."""
    import zstandard
    z = zstandard.ZstdCompressor(level=zstd_level, write_checksum=True)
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


def smaller_ogg(data, mode=3, is_sfx=False):
    """Encodes OGG/WAV/MP3 to Vita-tuned Ogg Vorbis (same engine as codec.wasm)."""
    return audio_convert(data, mode, is_sfx)


def is_sfx_path(rel):
    low = '/' + rel.lower().replace('\\', '/')
    return any(tok in low for tok in ('/se/', '/sound/', '/me/'))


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
    return bool(re.fullmatch(r'save.*\.r[xv]data2?|save\d+\.lsd|savedata\.\d+|.*\.(rpgsave|rmmzsave|sav)', parts[-1]) or
                len(top) == 1 and re.fullmatch(r'[^.]*save[^.]*(\.(r[xv]data2?|dat|sav|bak|lsd))?', top[0]) or
                len(top) > 1 and re.fullmatch(r'saves?(files?|_.*)?|userdata', top[0]) or
                (len(top) > 2 and top[0] == 'data' and top[1] == 'save') or
                len(top) == 2 and re.fullmatch(r'backups?', top[0]) and re.search(r'\.r[xv]data2?$', top[1]))


def _find_easyrpg(root):
    for d in [root, *sorted((x for x in root.iterdir() if x.is_dir()), key=lambda x: x.name.lower())]:
        try:
            names = {x.name.lower() for x in d.iterdir() if x.is_file()}
        except OSError:
            continue
        if 'rpg_rt.ldb' in names and 'rpg_rt.lmt' in names:
            return d
    return None


def _find_wolfrpg(root):
    for d in [root, *sorted((x for x in root.iterdir() if x.is_dir()), key=lambda x: x.name.lower())]:
        try:
            items = {x.name.lower(): x for x in d.iterdir()}
        except OSError:
            continue
        if any(n.endswith('.wolf') and items[n].is_file() for n in items):
            return d
        if 'data' in items and items['data'].is_dir():
            try:
                ditems = {x.name.lower(): x for x in items['data'].iterdir()}
            except OSError:
                continue
            if any(n.endswith('.wolf') and ditems[n].is_file() for n in ditems) or \
               ('basicdata' in ditems and ditems['basicdata'].is_dir()):
                return d
    return None


def _find_dante(root):
    for d in [root, *sorted((x for x in root.iterdir() if x.is_dir()), key=lambda x: x.name.lower())]:
        if E.is_dante_dir(d):
            return d, None
    found = E.find_pc98_dante_disk(root)
    if found:
        return found[0].parent, found
    return None, None


class Game:
    leave_out, no_saves = (), False      # patterns of paths inside the game folder; whether saves are copied
    few_files = True                     # all that the runtimes read goes into the container, not only an MV/MZ game's pictures and data

    def __init__(self, root, key_hex=None):
        self.root = root
        self.dante_disk = None           # (disk_path, folder_in_disk, cluster, dante_ver) when extracting from .hdi
        pages = [p.parent for p in [root / 'www/index.html', root / 'index.html', *root.glob('*/www/index.html'), *root.glob('*/index.html')]
                 if (p.parent / 'js').is_dir() and (p.parent / 'data').is_dir()]
        inis = [p.parent for p in [*root.glob('*'), *root.glob('*/*')] if p.suffix.lower() == '.ini' and rgss_ini(p)]
        self.www = pages[0] if pages else None
        if self.www:
            self.home = self.www
            self.engine = 'MV/MZ'
        elif (wf := _find_wolfrpg(root)) is not None:
            self.home = wf
            self.engine = 'WolfRPG'
        elif (er := _find_easyrpg(root)) is not None:
            self.home = er
            self.engine = '2000/2003'
        elif inis:
            self.home = inis[0]
            self.engine = 'RGSS'
        else:
            dhome, ddisk = _find_dante(root)
            if dhome is not None:
                self.home = dhome
                self.dante_disk = ddisk
                self.engine = 'Dante 98'
            else:
                sys.exit('Not a supported game (RPG Maker XP/VX/VX Ace/MV/MZ/2000/2003, WOLF RPG Editor, or Dante 98)')
        self.key = mv_key(self.www, key_hex) if self.www else None
        self.manual_key_used = bool(key_hex and self.key)
        if self.manual_key_used:
            # Verify user-supplied key against the first encrypted asset if one exists.
            sample = next((p for p in self.www.rglob('*') if p.is_file() and p.suffix.lower() in ('.rpgmvp', '.rpgmvo', '.png_', '.ogg_')), None)
            if sample is not None:
                raw = sample.read_bytes()[:32]
                if raw[:5] == b'RPGMV' and not mv_key_matches(raw, self.key):
                    sys.exit(f'--key does not match {sample.relative_to(self.root)} (wrong encryption key)')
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
        if name.startswith('._') and len(name) > 2:
            parent = rel.rsplit('/', 1)[0] + '/' if '/' in rel else ''
            if (parent + name[2:]).lower() in have:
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
        elif self.engine == 'RGSS' and re.search(r'\.rgss(ad|2a|3a)\.(old|bak|orig)$', name, re.I):
            return 'old archive'
        elif self.engine == '2000/2003':
            if name.lower() in ('rpg_rt.exe', 'harmony.dll', 'oldharmony.dll', 'ultimate_rt_eb.dll'):
                return 'Windows player'
        elif self.engine == 'WolfRPG':
            if name.lower().endswith(('.exe', '.dll', '.msi', '.bak')):
                return 'Windows player'
        elif self.engine == 'Dante 98':
            if self.dante_disk is not None:
                return 'PC emulator / disk image'
            if name.lower() != 'rpg.exe' and name.lower().endswith(('.exe', '.dll', '.pdf', '.chm')):
                return 'PC emulator / docs'
            if name.lower() in E.PC98_DOS_JUNK:
                return 'MS-DOS system file'
        return None

    def drawn(self, rel):
        """A picture the game only draws (rules.js: drawn): eligible for direct GPU blocks on Vita."""
        folders = rel.lower().split('/')[:-1]
        if self.www:
            return 'img' in folders and not any(s in f for f in folders for s in READ)
        if self.engine == 'RGSS':
            return 'graphics' in folders and bool(RGSS_DRAWN & set(folders))
        return False

    def stored_size(self, rel, w, h):
        """The size a large picture has on the Vita, or (0, 0) to keep it full size."""
        if w * h < 262144 or max(w, h) < 512:
            return 0, 0
        folders = rel.lower().split('/')[:-1]
        if any(s in f for f in folders for s in SHEETS):
            return 0, 0
        stem = Path(rel).name.split('.')[0]
        if stem.startswith(('$', '!')) or re.search(r'sheet|_\d+x\d+$|\[\d+[x,-]\d+\]', stem, re.I):
            return 0, 0
        if self.www:
            if self.shown >= 0.96 or stem.lower() in self.zoomed:
                return 0, 0
            known = {'pictures', 'parallaxes', 'battlebacks1', 'battlebacks2', 'titles1', 'titles2'}
            near = 0.9 * self.screen[0] <= w and 0.9 * self.screen[1] <= h and w <= 2 * self.screen[0] and h <= 2 * self.screen[1]
            if not known & set(folders) and not near:
                return 0, 0
            s = min(self.shown, 2048 / w, 2048 / h)
            return max(1, math.ceil(w * s)), max(1, math.ceil(h * s))
        if self.engine in ('RGSS', 'WolfRPG') and (w > 960 or h > 544) and bool(RGSS_CG_DIRS & set(folders)):
            s = min(960 / w, 544 / h)
            return max(1, math.ceil(w * s)), max(1, math.ceil(h * s))
        return 0, 0

    def in_container(self, rel):
        """Files only the runtime's own file layer reads; the launcher and the players read the rest."""
        if self.engine in ('2000/2003', 'WolfRPG', 'Dante 98'):
            return False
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
        snd = getattr(args, 'sound', 'auto')
        if snd == 'auto':
            self.sound_mode = 0 if args.pictures == 'lossless' else (3 if args.pictures == 'small' else 4)
            self.sound_label = 'keep' if self.sound_mode == 0 else ('small' if self.sound_mode == 3 else 'balanced')
        else:
            self.sound_mode = 0 if snd == 'keep' else (3 if snd == 'small' else 4)
            self.sound_label = snd
        self.have_lower = set()
        self.locked_assets = False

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

    def audio_allowed(self, ext):
        if ext not in SOUNDS:
            return False
        if self.g.www and ext in ('.mp3', '.mp3_'):
            return False
        return True

    def is_minifiable_json(self, rel):
        if not self.g.www or not rel.startswith(self.g.prefix):
            return False
        local = rel[len(self.g.prefix):].lower()
        return local.startswith('data/') and local.endswith('.json') and local != 'data/system.json'

    def convert(self, rel, data):
        """(kind of file, how it is stored, new bytes[, renamed_ext])."""
        ext = Path(rel).suffix.lower()
        if ext in PICTURES:
            if self.g.engine == '2000/2003':
                # EasyRPG requires standard PNG/XYZ/BMP with exact palette index 0 transparency (no HPIC/WebP).
                if ext == '.bmp':
                    target_png = rel[:-len(ext)] + '.png'
                    if target_png.lower() not in self.have_lower:
                        out = E.bmp_to_indexed_png(data)
                        if out:
                            return 'picture', 'lossless indexed PNG', out, '.png'
                return 'picture', 'original', data
            inner, header = mv_open(data, self.g.key)
            if data[:5] == b'RPGMV' and header is None:
                self.locked_assets = True
                return 'picture', 'original', data
            low = rel.lower()
            # Read by the launcher, or by the Essentials natives straight from the PNG.
            plain = '/titles' in low or low.startswith('icon/') or '/icon/' in low or \
                    (self.g.engine == 'RGSS' and '/tilesets/' in low) or Path(low).stem in self.g.decoded
            # JPEG decoders differ by a few levels, so no copy of one is the same picture everywhere. The name may say .png.
            mode = self.mode_for(rel)
            if inner[:3] == b'\xff\xd8\xff' and (plain or mode == 0):
                return 'picture', 'original', data
            w, h = C.c_int32(), C.c_int32()
            if not lib().hp_probe(inner, C.c_uint64(len(inner)), C.byref(w), C.byref(h)) or w.value * h.value > 1 << 26:
                return 'picture', 'original', data
            full = self.a.full_size or MODES[mode] in ('balanced', 'lossless')
            stored = (0, 0) if full else self.g.stored_size(rel, w.value, h.value)
            speed_code = SPEEDS.get(getattr(self.a, 'speed', 'standard'), 0)
            made = picture(inner, 0 if plain else mode, not plain, stored, self.g.shown, self.g.drawn(rel), speed=speed_code)
            if not made or made[1].kind == 0:
                return 'picture', 'original', data
            out, r = made
            how = KINDS[r.kind] + (' at Vita size' if r.storedW < r.width else '')
            return 'picture', how, mv_close(out, header, self.g.key)
        if ext in SOUNDS:
            if self.sound_mode and self.audio_allowed(ext):
                inner, header = mv_open(data, self.g.key)
                if data[:5] == b'RPGMV' and header is None:
                    self.locked_assets = True
                    return 'sound', 'original', data
                sfx = is_sfx_path(rel)
                out = audio_convert(inner, self.sound_mode, sfx)
                if out:
                    label = 'Vorbis (small)' if self.sound_mode == 3 else 'Vorbis (balanced)'
                    if self.g.engine == '2000/2003' and ext != '.ogg':
                        target_ogg = rel[:-len(ext)] + '.ogg'
                        if target_ogg.lower() not in self.have_lower:
                            return 'sound', label, out, '.ogg'
                        return 'sound', 'original', data
                    return 'sound', label, mv_close(out, header, self.g.key)
            return 'sound', 'original', data
        if ext in VIDEOS:
            return 'video', 'original', data
        if ext == '.json' and self.is_minifiable_json(rel):
            out = minify_json(data)
            if out is not None:
                return 'data', 'minified JSON', out
            return 'data', 'original', data
        if ext == '.ttf':
            out = optimize_font(data, strip_hinting=bool(self.g.www))
            if out is not None:
                return 'fonts', 'trimmed font', out
            return 'fonts', 'original', data
        kind = {'.wav': 'sound', '.mp3': 'sound', '.mid': 'sound', '.wma': 'sound', '.m4a': 'sound',
                '.json': 'data', '.rvdata2': 'data', '.rxdata': 'data', '.rvdata': 'data', '.js': 'data', '.txt': 'data',
                '.lmu': 'data', '.ldb': 'data', '.lmt': 'data', '.xyz': 'picture', '.mps': 'data', '.dat': 'data',
                '.ttf': 'fonts', '.otf': 'fonts', '.exe': 'Windows files', '.dll': 'Windows files'}.get(ext, 'other')
        return kind, 'original', data

    def sources(self):
        """Every file: (relative path, size, inside) where inside is None, ('rgss', ...), ('wolf', ...), or ('fat', ...)."""
        files, archives = [], []
        for d, dirs, names in os.walk(self.g.root):
            dirs.sort()
            for n in sorted(names):
                p = Path(d, n)
                if p.is_symlink() or not p.is_file():
                    continue
                files.append((p.relative_to(self.g.root).as_posix(), p.stat().st_size, None))
        have = {f[0].lower() for f in files}
        self.have_lower = have
        # Dante 98 inside a PC-98 disk image: drop external disk/emulator junk and extract game files from FAT.
        if self.g.engine == 'Dante 98' and self.g.dante_disk is not None:
            disk_path, _, cluster, _ = self.g.dante_disk
            drop = [(*f, self.g.dropped(f[0], have) or 'PC emulator / disk image') for f in files]
            with E.Pc98Fat(disk_path) as fat:
                extracted = fat.walk_files(cluster)
            if self.a.no_saves:
                extracted = [e for e in extracted if not is_save(e[0])]
            out = [(rel, sz, ('fat', disk_path.relative_to(self.g.root).as_posix(), cl)) for rel, sz, cl in extracted]
            return out, [], drop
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
            if self.g.engine == 'RGSS' and re.search(r'\.rgss(ad|2a|3a)$', f[0], re.I):
                version, members = rgss_members(self.g.root / f[0])
                archives.append(('rgss', f[0], version, members))
                out += [(raw.decode('utf-8', 'surrogateescape').replace('\\', '/'), n, ('rgss', f[0], raw, off, key)) for raw, off, n, key in members]
            elif self.g.engine == 'WolfRPG' and f[0].lower().endswith('.wolf'):
                info = E.dxa_open(self.g.root / f[0])
                if info is not None and info['members']:
                    archives.append(('wolf', f[0], info))
                    for raw_path, disp, off, usz, fkey, ssz, pr, hf in info['members']:
                        out.append((disp, usz, ('wolf', f[0], raw_path, off, fkey, ssz, pr, hf)))
                else:
                    out.append(f)
            else:
                out.append(f)
        return out, archives, drop

    def read(self, f):
        rel, size, inside = f
        if inside is None:
            return (self.g.root / rel).read_bytes()
        kind = inside[0]
        if kind == 'rgss':
            _, apath, _, off, key = inside
            with (self.g.root / apath).open('rb') as h:
                h.seek(off)
                data = h.read(size)
            if len(data) != size:
                raise ValueError(f'{apath}: {rel} is cut off')
            return rgss_crypt(data, key)
        if kind == 'wolf':
            _, apath, _, off, fkey, ssz, pr, hf = inside
            return E.dxa_read_member(self.g.root / apath, off, size, fkey, ssz, pr, hf)
        if kind == 'fat':
            _, dpath, cl = inside
            with E.Pc98Fat(self.g.root / dpath) as fat:
                data = fat.read_entry(size, cl)
            if data is None:
                raise ValueError(f'{dpath}: {rel} could not be read')
            return data
        raise ValueError(f'unknown source kind: {kind}')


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
        groups['picture' if ext in PICTURES else 'sound' if ext in SOUNDS else 'data' if p.is_minifiable_json(f[0]) else 'fonts' if ext == '.ttf' else 'rest'].append(f)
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
        if inside and inside[0] == 'rgss':
            apath, raw_name, off = inside[1], inside[2], inside[3]
            if apath not in self.archives:
                byname = collections.defaultdict(list)
                for m in rgss_members(self.copy / apath)[1]:
                    byname[m[0]].append(m)
                self.archives[apath] = byname      # only when complete: other threads look here
            for _, moff, n, key in self.archives[apath][raw_name]:
                with (self.copy / apath).open('rb') as h:
                    h.seek(moff)
                    data = rgss_crypt(h.read(n), key)
                if hashlib.sha256(data).hexdigest() == self.rows[f'{apath}|{off}|{rel}']['sha']:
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
    settings = {'version': VERSION, 'game': str(root), 'pictures': a.pictures, 'sound': p.sound_label, 'full_size': a.full_size,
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
    def ident(f):
        if f[2] is None:
            return f[0]
        k = f[2][0]
        if k == 'rgss':
            return f'{f[2][1]}|{f[2][3]}|{f[0]}'
        if k == 'wolf':
            return f'{f[2][1]}|{f[2][3]}|{f[0]}'
        return f'{f[2][1]}|{f[2][2]}|{f[0]}'
    made_by_content, reused, tinted = {}, [], []

    def one(f):
        fid = ident(f)
        src = g.root / (f[0] if f[2] is None else f[2][1])
        stamp = src.stat().st_mtime_ns
        old = done.get(fid)
        if old and old['stamp'] == stamp and old['before'] == f[1]:
            return old, False
        ext = Path(f[0]).suffix.lower()
        mode = MODES[p.mode_for(f[0])] if ext in PICTURES else p.sound_label if ext in SOUNDS else ''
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
            r = {'kind': 'video' if ext in VIDEOS else 'other', 'how': 'original', 'same': True, 'sha': h.hexdigest(), 'size': f[1], 'name': '', 'new_ext': ''}
        else:
            data = p.read(f)
            sha = hashlib.sha256(data).hexdigest()
            # The same bytes under a name with other rules may be stored in another way.
            key = sha + '|' + ext + '|' + os.path.dirname(f[0]) + '|' + p.variant(f[0]) + '|' + mode + '|' + str(is_sfx_path(f[0])) + '|' + str(p.is_minifiable_json(f[0]))
            r = made_by_content.get(key)
            if r is None:
                conv = p.convert(f[0], data)
                kind, how, out = conv[0], conv[1], conv[2]
                new_ext = conv[3] if len(conv) > 3 else ''
                same = (out == data) and not new_ext
                name = hashlib.sha256(out).hexdigest()
                if not same:
                    dst = state / 'files' / name
                    tmp = dst.with_name(f'{name}.{os.getpid()}.{hash(fid) & 0xffffff:x}.tmp')
                    tmp.write_bytes(out)
                    tmp.replace(dst)
                r = {'kind': kind, 'how': how, 'same': same, 'sha': name, 'size': len(out), 'name': '' if same else name, 'new_ext': new_ext}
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
    def out_rel(f):
        r = results[ident(f)]
        ne = r.get('new_ext', '')
        if ne:
            ext = Path(f[0]).suffix
            return f[0][:-len(ext)] + ne if ext else f[0] + ne
        return f[0]

    loose = [f for f in files if (f[2] is None or f[2][0] == 'fat') and not g.in_container(f[0])]
    inside = [f for f in files if (f[2] is None or f[2][0] == 'fat') and g.in_container(f[0])]
    for f in loose:
        dst = out / out_rel(f)
        dst.parent.mkdir(parents=True, exist_ok=True)
        r = results[ident(f)]
        if f[2] is not None and f[2][0] == 'fat':
            dst.write_bytes(content(f))
        else:
            shutil.copyfile(g.root / f[0] if r['same'] else state / 'files' / r['name'], dst)
            shutil.copystat(g.root / f[0], dst)
    pfx = '' if (g.engine == 'Dante 98' and g.dante_disk is not None) else g.prefix
    home = out / pfx
    home.mkdir(parents=True, exist_ok=True)
    manifest_bytes = None
    manifest_maps = 0
    if inside:
        byrel = {f[0][len(pfx):]: f for f in inside}
        # Build optional precomputed map dependency manifest + BFS volume locality ranks
        all_rels = {f[0][len(pfx):]: f for f in files if f[0].startswith(pfx)}
        manifest = M.build_manifest(g.engine, list(all_rels.keys()), lambda rel: p.read(all_rels[rel]))
        bfs_ranks = M.bfs_order_ranks(manifest) if manifest else {}
        if manifest and manifest.get('maps'):
            # Keep only paths present in container (or loose under game home)
            manifest_maps = len(manifest['maps'])
            manifest_bytes = json.dumps(manifest, separators=(',', ':'), ensure_ascii=False).encode('utf-8')
        def bfs_sort_key(rel):
            r = bfs_ranks.get(rel.lower())
            if r is not None:
                return (0, r[0], r[1], r[2], rel.lower())
            return (1, container_sort_key(rel)[0], 0, 0, rel.lower())
        entries = list(byrel.keys())
        if manifest_bytes is not None and 'hardrpg-manifest.json' not in {k.lower() for k in byrel}:
            entries.append('hardrpg-manifest.json')
        def container_read_entry(rel):
            if manifest_bytes is not None and rel == 'hardrpg-manifest.json':
                return manifest_bytes
            return content(byrel[rel])
        speed_code = SPEEDS.get(getattr(a, 'speed', 'standard'), 0)
        container_write(home, sorted(entries, key=bfs_sort_key), container_read_entry,
                        lambda rel: False if rel == 'hardrpg-manifest.json' else g.raw_in_container(rel),
                        zstd_level=SPEED_ZSTD[speed_code])
    for arc in archives:
        if arc[0] == 'rgss':
            _, path, version, members = arc
            items = {(f[2][2], f[2][3]): f for f in files if f[2] and f[2][0] == 'rgss' and f[2][1] == path}
            (out / path).parent.mkdir(parents=True, exist_ok=True)
            rgss_write(out / path, version, [(raw, items[raw, off]) for raw, off, n, key in members], content)
        elif arc[0] == 'wolf':
            _, path, info = arc
            items = {(f[2][2], f[2][3]): f for f in files if f[2] and f[2][0] == 'wolf' and f[2][1] == path}
            (out / path).parent.mkdir(parents=True, exist_ok=True)
            E.dxa_write(out / path, [(m[0], items[m[0], m[2]]) for m in info['members']], content, no_key=True)
    if inside:
        near = lambda path: path.startswith(pfx)
        orig_map = {rel: f[1] for rel, f in byrel.items()}
        if manifest_bytes is not None and 'hardrpg-manifest.json' not in {k.lower() for k in byrel}:
            orig_map['hardrpg-manifest.json'] = len(manifest_bytes)
        container_sizes(home, orig_map,
                        {**{f[0][len(pfx):]: (results[ident(f)]['size'], f[1]) for f in loose if near(f[0])},
                         **{arc[1][len(pfx):]: ((out / arc[1]).stat().st_size, (g.root / arc[1]).stat().st_size) for arc in archives if near(arc[1])}})

    # Read the finished copy back: every file must hold what was made of it.
    bad = []
    def check(what, data, f):
        if hashlib.sha256(data).hexdigest() != results[ident(f)]['sha']:
            bad.append(what)
    for f in loose:
        dst = out / out_rel(f)
        if results[ident(f)]['size'] <= 256 << 20:
            check(f[0], dst.read_bytes(), f)
        elif dst.stat().st_size != f[1]:
            bad.append(f[0])
    if inside:
        rows, load = container_read(home)
        was, near = container_sizes_read(home)
        for rel, f in byrel.items():
            check(f[0], load(rows[fnv(rel)]), f)
            if was[fnv(rel)] != f[1]:
                bad.append(f[0])
        if manifest_bytes is not None and 'hardrpg-manifest.json' not in {k.lower() for k in byrel}:
            if load(rows[fnv('hardrpg-manifest.json')]) != manifest_bytes:
                bad.append('hardrpg-manifest.json')
    for arc in archives:
        if arc[0] == 'rgss':
            _, path, version, members = arc
            items = {(f[2][2], f[2][3]): f for f in files if f[2] and f[2][0] == 'rgss' and f[2][1] == path}
            v, new = rgss_members(out / path)
            if [m[0] for m in new] != [m[0] for m in members]:
                bad.append(path)
            with (out / path).open('rb') as h:
                for (raw, off, n, key), (_, noff, nn, nkey) in zip(members, new):
                    h.seek(noff)
                    check(f'{path}: {raw!r}', rgss_crypt(h.read(nn), nkey), items[raw, off])
        elif arc[0] == 'wolf':
            _, path, info = arc
            items = {(f[2][2], f[2][3]): f for f in files if f[2] and f[2][0] == 'wolf' and f[2][1] == path}
            reopen = E.dxa_open(out / path)
            if not reopen or len(reopen['members']) != len(info['members']):
                bad.append(path)
            else:
                by_raw = {m[0]: m for m in reopen['members']}
                for orig_m in info['members']:
                    nm = by_raw.get(orig_m[0])
                    if nm is None:
                        bad.append(f'{path}: {orig_m[1]}')
                    else:
                        check(f'{path}: {orig_m[1]}', E.dxa_read_member(out / path, nm[2], nm[3], nm[4], nm[5], nm[6], nm[7]), items[orig_m[0], orig_m[2]])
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
    # The CLI couples audio to the picture preset unless the user overrides it.
    preset = a.pictures
    if (preset not in ('lossless', 'balanced', 'small') or getattr(a, 'sound', 'auto') != 'auto'
            or (a.full_size and preset != 'lossless') or any(settings.get(k) for k in ('pictures_for', 'keep_audio', 'original'))):
        preset = 'custom'
    report = {'packer_version': PACKER_VERSION, 'made_with': 'HardRPG Game Packer (native)',
              'settings': {**settings, 'game': g.root.name, 'preset': preset, 'manual_key_used': g.manual_key_used},
              'engine': g.engine, 'screen': g.screen, 'seconds': round(seconds, 1),
              'before': sum(before), 'after': sum(after), 'files_before': len(before), 'files_after': len(after),
              'card_before_64k': card(before), 'card_after_64k': card(after),
              'manifest_maps': manifest_maps,
              'container_order': 'map-bfs' if manifest_maps else ('folder-locality' if inside else 'loose'),
              'kinds': [{'kind': k, 'how': h, 'files': v[0], 'before': v[1], 'after': v[2]} for (k, h), v in sorted(by.items())],
              'left_out': dict(gone), 'left_out_files': [f[0] for f in drop], **p.report()}
    # The report belongs to the installed game. Its length stabilizes once
    # updating the totals no longer adds digits.
    report['files_after'] += 1
    payload, allocated = sum(after), card(after)
    while True:
        data = json.dumps(report, indent=1, ensure_ascii=False, default=str).encode('utf-8', 'replace')
        if report['after'] == payload + len(data):
            break
        report['after'] = payload + len(data)
        report['card_after_64k'] = allocated + card([len(data)])
    (home / 'hardrpg-packed.json').write_bytes(data)
    after.append(len(data))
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
    if p.locked_assets:
        print('  Note: encrypted files were skipped (no readable encryptionKey in System.json). Pass --key <32-hex> to pack them.')
    print(f'  size        {mb(sum(before))} -> {mb(sum(after))}  ({100 * sum(after) / max(1, sum(before)):.0f}%)')
    print(f'  on the card {mb(card(before))} -> {mb(card(after))}  (64 KB clusters, {len(before)} -> {len(after)} files)')
    if card(after) > card(before):
        print('  More space is needed with 64 KiB allocation units because each file occupies whole blocks.')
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
        for folder in (files, www[0]):
            path = folder.get('hardrpg-packed.json')
            try:
                if path and path.is_file() and path.stat().st_size <= 8 << 20:
                    version = json.loads(path.read_bytes()).get('packer_version')
                    if isinstance(version, str) and re.fullmatch(r'[0-9]{1,6}(?:\.[0-9]{1,6}){2}', version):
                        return f'already packed for HardRPG with Game Packer v{version}'
            except (OSError, ValueError, AttributeError, RecursionError):
                pass
        return 'already packed for HardRPG (packer version unknown)'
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
        return 'game' if 'rpg_rt.lmt' in files else 'not complete: RPG_RT.lmt is missing'
    if any(n.endswith('.wolf') for n in (*files, *data[0])) or 'basicdata' in data[1]:
        return 'game'
    if E.is_dante_dir(d) or E.find_pc98_dante_disk(d):
        return 'game'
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
    nothing = 'no supported RPG game in it'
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
    ap.add_argument('--version', action='version', version=f'HardRPG Game Packer v{PACKER_VERSION}')
    ap.add_argument('game', type=Path)
    ap.add_argument('folders', type=Path, nargs='*', metavar='NEW_FOLDER')
    ap.add_argument('--many', action='store_true')
    ap.add_argument('--replace', action='store_true')
    ap.add_argument('--pictures', choices=MODES, default='balanced')
    ap.add_argument('--speed', choices=list(SPEEDS), default='standard',
                    help='standard (default, fast high quality), fast (lowest CPU for laptops/phones), max (Zstd 19 exhaustive)')
    ap.add_argument('--sound', choices=['auto', 'keep', 'balanced', 'small'], default='auto')
    ap.add_argument('--key', default=None, metavar='HEX32', help='32-hex MV/MZ encryption key when System.json is missing or encrypted')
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
    ap.add_argument('--jobs', type=int, default=max(1, os.cpu_count() or 4))
    a = ap.parse_args()
    if a.pictures == 'lossless':
        a.full_size = True
    if not a.many and not a.game.is_dir():
        sys.exit(f'{a.game} is not a folder')
    if any(x.rpartition('=')[2] not in MODES or '=' not in x for x in a.pictures_for):
        ap.error('--pictures-for PATTERN=SETTING, with one of ' + ', '.join(MODES))
    Game.few_files = not a.loose_files
    if a.many:
        if not a.folders:
            ap.error('--many OUT_FOLDER needs at least one folder with games')
        return pack_many(a)
    if len(a.folders) > 1:
        ap.error('one game and one new folder, or --many')
    g = Game(a.game.absolute(), key_hex=a.key)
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

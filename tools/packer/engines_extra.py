"""Extra engine support for HardRPG Game Packer:
- RPG Maker 2000 / 2003 (EasyRPG): detection + lossless 8-bit indexed BMP -> PNG (preserving palette index 0)
- OpenDT (Dante 98 / Dante 98 II / PC-98): FAT12/FAT16 disk image reader (matching src/native_launcher/pc98_fat.h)
- WOLF RPG Editor: DXArchive v8 (.wolf) reader/writer (matching backends/wolfrpg/runtime/data_wolf.rb)

Copyright (C) 2026 Asukate - GNU General Public License v3.
"""
import hashlib, os, struct, zlib
from pathlib import Path

# ==============================================================================
# 1. RPG Maker 2000 / 2003 (EasyRPG) — Lossless 8-bit indexed BMP -> PNG
# ==============================================================================
def _png_chunk(tag, body):
    return struct.pack('>I', len(body)) + tag + body + struct.pack('>I', zlib.crc32(tag + body) & 0xffffffff)


def bmp_to_indexed_png(data):
    """Losslessly converts an 8-bit or 4-bit paletted BMP to an 8-bit indexed PNG,
    preserving exact palette order (EasyRPG uses palette index 0 as transparent).
    Returns PNG bytes if smaller than the BMP, else None."""
    if len(data) < 54 or data[:2] != b'BM':
        return None
    pixel_off = struct.unpack_from('<I', data, 10)[0]
    dib_size = struct.unpack_from('<I', data, 14)[0]
    if dib_size < 40 or 14 + dib_size > len(data):
        return None
    w, h_raw = struct.unpack_from('<ii', data, 18)
    planes, bpp, comp = struct.unpack_from('<HHI', data, 26)
    colors_used = struct.unpack_from('<I', data, 46)[0]
    if w <= 0 or h_raw == 0 or planes != 1 or bpp not in (4, 8) or comp != 0:
        return None
    top_down = h_raw < 0
    h = abs(h_raw)
    if w > 16384 or h > 16384:
        return None
    ncolors = colors_used if (0 < colors_used <= (1 << bpp)) else (1 << bpp)
    pal_off = 14 + dib_size
    if pal_off + ncolors * 4 > len(data):
        return None
    plte = bytearray(ncolors * 3)
    for i in range(ncolors):
        b, g, r = data[pal_off + i * 4:pal_off + i * 4 + 3]
        plte[i * 3] = r
        plte[i * 3 + 1] = g
        plte[i * 3 + 2] = b
    row_stride = ((w * bpp + 31) // 32) * 4
    if pixel_off + row_stride * h > len(data):
        return None
    scanlines = bytearray()
    for y in range(h):
        src_y = y if top_down else (h - 1 - y)
        row_start = pixel_off + src_y * row_stride
        scanlines.append(0)  # PNG filter type 0 (None)
        if bpp == 8:
            scanlines.extend(data[row_start:row_start + w])
        else:
            row = data[row_start:row_start + (w + 1) // 2]
            for x in range(w):
                byte = row[x >> 1]
                scanlines.append((byte >> 4) if (x & 1) == 0 else (byte & 0x0F))
    ihdr = struct.pack('>IIBBBBB', w, h, 8, 3, 0, 0, 0)  # 8-bit indexed
    idat = zlib.compress(bytes(scanlines), 9)
    out = b'\x89PNG\r\n\x1a\n' + _png_chunk(b'IHDR', ihdr) + _png_chunk(b'PLTE', bytes(plte)) + \
          _png_chunk(b'IDAT', idat) + _png_chunk(b'IEND', b'')
    return out if len(out) < len(data) else None


# ==============================================================================
# 2. OpenDT (Dante 98 / Dante 98 II / PC-98) — FAT12/FAT16 Disk Reader
# ==============================================================================
PC98_DISK_EXTS = {'.hdi', '.nhd', '.hdd', '.thd', '.fdi', '.hdm'}
PC98_DOS_JUNK = {
    'io.sys', 'msdos.sys', 'command.com', 'dblspace.bin', 'drvspace.bin',
    'autoexec.bat', 'config.sys', 'himem.sys', 'emm386.exe', 'xmz.sys',
    'xmzenv.bat', 'msdos.bak', 'config.bak', 'autoexec.bak',
}


def is_dante_dir(folder: Path) -> int:
    """1 = Dante 98, 2 = Dante 98 II, 0 = not a Dante 98 folder."""
    try:
        items = {x.name.lower(): x for x in folder.iterdir()}
    except OSError:
        return 0
    if 'dat_rpg' in items and items['dat_rpg'].is_dir() and 'dat_map' in items and items['dat_map'].is_dir():
        try:
            if any(x.name.lower() == 'player.dat' and x.is_file() for x in items['dat_rpg'].iterdir()):
                return 2
        except OSError:
            pass
    if all(n in items and items[n].is_file() for n in ('player.dat', 'mapchip.dat', 'palet.dat')):
        return 1
    return 0


class Pc98Fat:
    """Python port of src/native_launcher/pc98_fat.h."""
    def __init__(self, path: Path):
        self.path = path
        self._f = path.open('rb')
        head = self._f.read(2 << 20)
        self.valid = False
        for at in range(0, len(head) - 511, 256):
            if self._try_boot(head, at):
                self.valid = True
                break
        if not self.valid:
            self.close()

    def close(self):
        if self._f:
            self._f.close()
            self._f = None

    def __enter__(self): return self
    def __exit__(self, *a): self.close()

    def _read_at(self, off, n):
        if off > 0x7fffffff:
            return None
        self._f.seek(off)
        d = self._f.read(n)
        return d if len(d) == n else None

    def _try_boot(self, h, at):
        b = h[at:at + 512]
        if b[0] not in (0xeb, 0xe9):
            return False
        bps = struct.unpack_from('<H', b, 11)[0]
        spc = b[13]
        res = struct.unpack_from('<H', b, 14)[0]
        nfats = b[16]
        nroot = struct.unpack_from('<H', b, 17)[0]
        total = struct.unpack_from('<H', b, 19)[0]
        media = b[21]
        spf = struct.unpack_from('<H', b, 22)[0]
        if not total:
            total = struct.unpack_from('<I', b, 32)[0]
        if bps not in (256, 512, 1024, 2048):
            return False
        if not spc or (spc & (spc - 1)) or spc > 64 or not res or res > 64 or not nfats or nfats > 2:
            return False
        if not nroot or nroot > 4096 or (nroot * 32) % bps or not spf or spf > 256 or media < 0xf0:
            return False
        first = res + nfats * spf + nroot * 32 // bps
        if total <= first:
            return False
        fat_off = at + res * bps
        fat = self._read_at(fat_off, spf * bps)
        if not fat or fat[0] < 0xf0 or fat[1] != 0xff:
            return False
        self.base = at
        self.fat_off = fat_off
        self.fat = fat
        self.bps = bps
        self.cluster_bytes = spc * bps
        self.root_entries = nroot
        self.root_off = fat_off + nfats * spf * bps
        self.data_off = self.root_off + nroot * 32
        self.clusters = (total - first) // spc
        self.fat16 = self.clusters >= 4085
        return True

    def _next(self, c):
        if self.fat16:
            return struct.unpack_from('<H', self.fat, c * 2)[0] if c * 2 + 1 < len(self.fat) else 0xffff
        i = c * 3 // 2
        if i + 1 >= len(self.fat):
            return 0xfff
        v = struct.unpack_from('<H', self.fat, i)[0]
        return (v >> 4) if (c & 1) else (v & 0xfff)

    def _read_chain(self, c, limit):
        end = 0xfff8 if self.fat16 else 0xff8
        guard = self.clusters + 2
        out = bytearray()
        while 2 <= c < end and len(out) < limit:
            if c >= self.clusters + 2 or guard <= 0:
                return None
            guard -= 1
            n = min(self.cluster_bytes, limit - len(out))
            chunk = self._read_at(self.data_off + (c - 2) * self.cluster_bytes, n)
            if chunk is None:
                return None
            out.extend(chunk)
            c = self._next(c)
        if limit != 0xffffffff and len(out) != limit:
            return None
        return bytes(out)

    @staticmethod
    def _part(p):
        s = []
        for i, c in enumerate(p):
            if i == 0 and c == 0x05:
                c = 0xe5
            if 0x21 <= c < 0x7f and c not in (ord('%'), ord('/'), ord('\\'), ord(':')):
                s.append(chr(c))
            elif c != 0x20:
                s.append(f'%{c:02X}')
            else:
                s.append(' ')
        return ''.join(s).rstrip(' ')

    def list(self, cluster=0):
        if cluster == 0:
            raw = self._read_at(self.root_off, self.root_entries * 32)
        else:
            raw = self._read_chain(cluster, 0xffffffff)
        if not raw:
            return []
        out = []
        for i in range(0, len(raw) - 31, 32):
            e = raw[i:i + 32]
            if e[0] == 0:
                break
            if e[0] == 0xe5 or e[11] == 0x0f or (e[11] & 0x08):
                continue
            name = self._part(e[0:8])
            ext = self._part(e[8:11])
            if ext:
                name += '.' + ext
            if name in ('', '.', '..'):
                continue
            is_dir = bool(e[11] & 0x10)
            cl = struct.unpack_from('<H', e, 26)[0]
            sz = struct.unpack_from('<I', e, 28)[0]
            out.append((name, is_dir, sz, cl))
        return out

    def read_entry(self, size, cluster):
        if size == 0:
            return b''
        return self._read_chain(cluster, size)

    def find_dante(self):
        """Returns (folder_path, cluster, engine_version) or None."""
        todo = [(0, '', 0)]
        i = 0
        while i < len(todo) and i < 256:
            cl, path, depth = todo[i]
            i += 1
            entries = self.list(cl)
            names = {n.lower(): (is_dir, cl2) for n, is_dir, _, cl2 in entries}
            eng = 0
            if 'dat_rpg' in names and names['dat_rpg'][0] and 'dat_map' in names and names['dat_map'][0]:
                if any(n.lower() == 'player.dat' and not d for n, d, _, _ in self.list(names['dat_rpg'][1])):
                    eng = 2
            elif all(k in names and not names[k][0] for k in ('player.dat', 'mapchip.dat', 'palet.dat')):
                eng = 1
            if eng:
                return path, cl, eng
            if depth < 3:
                for n, is_dir, _, cl2 in entries:
                    if is_dir and cl2:
                        todo.append((cl2, f'{path}/{n}' if path else n, depth + 1))
        return None

    def walk_files(self, cluster, prefix=''):
        """Returns [(rel_path, size, cluster)] under a directory cluster, skipping DOS system junk at root."""
        out = []
        for n, is_dir, sz, cl in self.list(cluster):
            if not prefix and n.lower() in PC98_DOS_JUNK:
                continue
            rel = f'{prefix}/{n}' if prefix else n
            if is_dir and cl:
                out.extend(self.walk_files(cl, rel))
            elif not is_dir:
                out.append((rel, sz, cl))
        return out


def find_pc98_dante_disk(root: Path):
    """Returns (disk_path, dante_folder_in_disk, cluster, engine_version) or None."""
    cands = []
    for p in sorted([*root.glob('*'), *root.glob('*/*')], key=lambda x: (len(x.parts), x.name.lower())):
        if p.is_file() and p.suffix.lower() in PC98_DISK_EXTS:
            cands.append(p)
    for p in cands:
        try:
            with Pc98Fat(p) as fat:
                if not fat.valid:
                    continue
                found = fat.find_dante()
                if found:
                    return p, *found
        except OSError:
            continue
    return None


# ==============================================================================
# 3. WOLF RPG Editor — DXArchive v8 (.wolf) Reader & Writer
# ==============================================================================
DXA_VERSION = 8
DXA_HEAD_SIZE = 64
DXA_FILEHEAD_SIZE = 72
DXA_DIR_SIZE = 32
DXA_FLAG_NO_KEY = 0x00000001
DXA_FLAG_NO_HEAD_PRESS = 0x00000002
DXA_ATTR_DIR = 0x00000010
DXA_SENTINEL64 = 0xFFFFFFFFFFFFFFFF
DXA_DEFAULT_KEY = b'DXBDXARC'

DXA_KNOWN_KEYS = [
    b'WLFRPrO!p(;s5((8P@((UFWlu$#5(=',
    bytes([0x0F, 0x53, 0xE1, 0x3E, 0x8E, 0xB5, 0x41, 0x91, 0x52, 0x16, 0x55, 0xAE, 0x34, 0xC9,
           0x8F, 0x79, 0x59, 0x2F, 0x59, 0x6B, 0x95, 0x19, 0x9B, 0x1B, 0x35, 0x9A, 0x2F, 0xDE,
           0xC9, 0x7C, 0x12, 0x96, 0xC3, 0x14, 0xB5, 0x0F, 0x53, 0xE1, 0x3E, 0x8E]),
    bytes([0x31, 0xF9, 0x01, 0x36, 0xA3, 0xE3, 0x8D, 0x3C, 0x7B, 0xC3, 0x7D, 0x25, 0xAD, 0x63,
           0x28, 0x19, 0x1B, 0xF7, 0x8E, 0x6C, 0xC4, 0xE5, 0xE2, 0x76, 0x82, 0xEA, 0x4F, 0xED,
           0x61, 0xDA, 0xE0, 0x44, 0x5B, 0xB6, 0x46, 0x3B, 0x06, 0xD5, 0xCE, 0xB6, 0x78, 0x58,
           0xD0, 0x7C, 0x82]),
    b"nGui9('&1=@3#a",
    b'Ph=X3^]o2A(,1=@3#a',
]


def _dxa_key_create(source: bytes) -> bytes:
    src = source + DXA_DEFAULT_KEY if len(source) < 4 else source
    even = src[0::2]
    odd = src[1::2]
    crc0 = zlib.crc32(even) & 0xffffffff
    crc1 = zlib.crc32(odd) & 0xffffffff
    return struct.pack('<I', crc0) + struct.pack('<I', crc1)[:3]


def dxa_xor_cycle(data: bytes, key: bytes, start_pos: int) -> bytes:
    if not key or not data:
        return data
    off = start_pos % 7
    k7 = (key[off:] + key[:off])
    n = len(data)
    reps = (n + 6) // 7
    mask = (k7 * reps)[:n]
    return (int.from_bytes(data, 'little') ^ int.from_bytes(mask, 'little')).to_bytes(n, 'little')


def _dxa_upper_bytes(name: bytes) -> bytes:
    out = bytearray()
    i, n = 0, len(name)
    while i < n:
        b = name[i]
        if (0x81 <= b <= 0x9F) or (0xE0 <= b <= 0xFC):
            out.append(b)
            out.append(name[i + 1] if i + 1 < n else 0)
            i += 2
        else:
            out.append(b - 32 if 97 <= b <= 122 else b)
            i += 1
    return bytes(out)


def _bits_read(data: bytes, pos: int, n: int):
    v = 0
    ln = len(data)
    for i in range(n):
        bp = pos + i
        b = data[bp >> 3] if (bp >> 3) < ln else 0
        v = (v << 1) | ((b >> (7 - (bp & 7))) & 1)
    return v, pos + n


def _dxa_huffman_size(data: bytes) -> int:
    sb, pos = _bits_read(data, 0, 6)
    orig, _ = _bits_read(data, pos, sb + 1)
    return orig


def _dxa_huffman_decode(data: bytes) -> bytes:
    sb, pos = _bits_read(data, 0, 6)
    orig_size, pos = _bits_read(data, pos, sb + 1)
    pb, pos = _bits_read(data, pos, 6)
    _, pos = _bits_read(data, pos, pb + 1)
    weight = [0] * 256
    prev = 0
    for i in range(256):
        db, pos = _bits_read(data, pos, 3)
        db = (db + 1) * 2
        minus, pos = _bits_read(data, pos, 1)
        diff, pos = _bits_read(data, pos, db)
        prev = (prev - diff) & 0xffff if minus else (prev + diff) & 0xffff
        weight[i] = prev
    nw = weight + [0] * 255
    child_l = [-1] * 511
    child_r = [-1] * 511
    parent = [-1] * 511
    data_num = 256
    node_num = 256
    while data_num > 1:
        min1 = min2 = -1
        idx = seen = 0
        while seen < data_num:
            if parent[idx] == -1:
                seen += 1
                if min1 == -1 or nw[min1] > nw[idx]:
                    min2 = min1
                    min1 = idx
                elif min2 == -1 or nw[min2] > nw[idx]:
                    min2 = idx
            idx += 1
        nw[node_num] = nw[min1] + nw[min2]
        child_l[node_num] = min1
        child_r[node_num] = min2
        parent[min1] = parent[min2] = node_num
        node_num += 1
        data_num -= 1
    root = 510
    out = bytearray(orig_size)
    bp = (pos + 7) // 8
    ln = len(data)
    cur = data[bp] if bp < ln else 0
    bc = 0
    for n in range(orig_size):
        node = root
        while node > 255:
            if bc == 8:
                bp += 1
                cur = data[bp] if bp < ln else 0
                bc = 0
            bit = cur & 1
            cur >>= 1
            bc += 1
            node = child_r[node] if bit else child_l[node]
        out[n] = node
    return bytes(out)


def _dxa_lz_decode(data: bytes) -> bytes:
    dest_size, total_src = struct.unpack_from('<II', data, 0)
    src_left = total_src - 9
    keycode = data[8]
    out = bytearray(dest_size)
    sp, dp = 9, 0
    while src_left > 0:
        b = data[sp]
        if b != keycode:
            out[dp] = b
            dp += 1; sp += 1; src_left -= 1
            continue
        if data[sp + 1] == keycode:
            out[dp] = keycode
            dp += 1; sp += 2; src_left -= 2
            continue
        code = data[sp + 1]
        if code > keycode:
            code -= 1
        sp += 2; src_left -= 2
        conbo = code >> 3
        if code & 4:
            conbo |= data[sp] << 5
            sp += 1; src_left -= 1
        conbo += 4
        idx_sz = code & 3
        if idx_sz == 0:
            idx = data[sp]; sp += 1; src_left -= 1
        elif idx_sz == 1:
            idx = struct.unpack_from('<H', data, sp)[0]; sp += 2; src_left -= 2
        else:
            idx = struct.unpack_from('<H', data, sp)[0] | (data[sp + 2] << 16); sp += 3; src_left -= 3
        idx += 1
        if idx < conbo:
            num = idx
            while conbo > num:
                out[dp:dp + num] = out[dp - num:dp]
                dp += num; conbo -= num; num += num
            if conbo:
                out[dp:dp + conbo] = out[dp - num:dp - num + conbo]
                dp += conbo
        else:
            out[dp:dp + conbo] = out[dp - idx:dp - idx + conbo]
            dp += conbo
    return bytes(out)


def _dxa_plausible(blob: bytes, file_table_start: int, dir_table_start: int) -> bool:
    if dir_table_start + DXA_DIR_SIZE > len(blob):
        return False
    _, _, fnum, faddr = struct.unpack_from('<4Q', blob, dir_table_start)
    if fnum > 200000:
        return False
    if file_table_start + faddr + fnum * DXA_FILEHEAD_SIZE > len(blob):
        return False
    if fnum == 0:
        return len(blob) <= 128
    first = file_table_start + faddr
    name_addr, attrs = struct.unpack_from('<2Q', blob, first)
    if name_addr + 4 > len(blob) or attrs >= 0x10000:
        return False
    pack_num = struct.unpack_from('<H', blob, name_addr)[0]
    return pack_num <= len(blob) // 4


def dxa_open(path: Path):
    """Opens a DXArchive v8 (.wolf) archive.
    Returns dict {data_start, key_string, no_key, members: [(raw_path, display_path, offset, size, file_key)]}
    or None if unsupported/encrypted with unknown key/compressed file entries."""
    file_size = path.stat().st_size
    if file_size < DXA_HEAD_SIZE:
        return None
    with path.open('rb') as f:
        head = f.read(DXA_HEAD_SIZE)
        if head[:2] != b'DX':
            return None
        ver, head_size = struct.unpack_from('<HI', head, 2)
        if ver != DXA_VERSION:
            return None
        data_start, name_start, file_start, dir_start = struct.unpack_from('<4Q', head, 8)
        flags = struct.unpack_from('<I', head, 44)[0]
        no_key = bool(flags & DXA_FLAG_NO_KEY)
        no_head_press = bool(flags & DXA_FLAG_NO_HEAD_PRESS)
        if name_start > (1 << 48) or name_start >= file_size:
            return None
        f.seek(name_start)
        raw_table = f.read(head_size) if no_head_press else f.read()
        if not raw_table or (no_head_press and len(raw_table) < head_size):
            return None

    def try_key(kstr):
        if kstr is None:
            dec = raw_table
        else:
            key = _dxa_key_create(kstr[:63])
            dec = dxa_xor_cycle(raw_table, key, 0)
        if no_head_press:
            blob = dec
        else:
            try:
                hsz = _dxa_huffman_size(dec)
                if hsz <= 9 or hsz > head_size * 4 + 4096:
                    return None
                lz = _dxa_huffman_decode(dec)
                if len(lz) < 9 or struct.unpack_from('<I', lz, 0)[0] != head_size:
                    return None
                blob = _dxa_lz_decode(lz)
            except Exception:
                return None
        if len(blob) < head_size or not _dxa_plausible(blob, file_start, dir_start):
            return None
        return blob

    blob = None
    used_kstr = None
    if no_key:
        blob = try_key(None)
    else:
        for ks in DXA_KNOWN_KEYS:
            b = try_key(ks)
            if b is not None:
                blob = b
                used_kstr = ks[:63]
                break
    if blob is None:
        return None

    def read_name(addr):
        pn = struct.unpack_from('<H', blob, addr)[0]
        if pn == 0:
            return b'', b''
        u_end = blob.find(b'\0', addr + 4)
        o_start = addr + 4 + pn * 4
        o_end = blob.find(b'\0', o_start)
        return blob[addr + 4:u_end], blob[o_start:o_end]

    members = []
    def walk(dir_off, prefix_raw, ancestors):
        _, _, fnum, faddr = struct.unpack_from('<4Q', blob, dir_start + dir_off)
        for i in range(fnum):
            fh = file_start + faddr + i * DXA_FILEHEAD_SIZE
            name_addr, attrs = struct.unpack_from('<2Q', blob, fh)
            daddr, dsize, press, huff = struct.unpack_from('<4Q', blob, fh + 40)
            upper, orig = read_name(name_addr)
            raw_path = (prefix_raw + b'/' + orig) if prefix_raw else orig
            if attrs & DXA_ATTR_DIR:
                if not walk(daddr, raw_path, [upper] + ancestors):
                    return False
            else:
                pre_huff = press if press != DXA_SENTINEL64 else dsize
                if huff != DXA_SENTINEL64:
                    # DxLib Huffman-compresses at most the first 24 KiB (24576 B) of a stream, storing the tail raw.
                    stored_sz = huff + max(0, pre_huff - 24576)
                else:
                    stored_sz = pre_huff
                if data_start + daddr + stored_sz > file_size:
                    return False
                fkey = None if no_key else _dxa_key_create(used_kstr + upper + b''.join(ancestors))
                try:
                    disp = raw_path.decode('cp932')
                except UnicodeDecodeError:
                    disp = raw_path.decode('utf-8', 'surrogateescape')
                # Tuple: (raw_path, display_path, offset, uncomp_size, fkey, stored_size, press_size, huff_size)
                members.append((raw_path, disp, data_start + daddr, dsize, fkey, stored_sz, press, huff))
        return True

    if not walk(0, b'', []):
        return None
    return {'data_start': data_start, 'key_string': used_kstr, 'no_key': no_key, 'members': members}


def dxa_read_member(path: Path, offset: int, uncomp_size: int, fkey, stored_size=None, press=DXA_SENTINEL64, huff=DXA_SENTINEL64):
    if uncomp_size == 0:
        return b''
    sz = uncomp_size if stored_size is None else stored_size
    with path.open('rb') as f:
        f.seek(offset)
        raw = f.read(sz)
    if len(raw) != sz:
        raise ValueError(f'{path.name}: member is cut off')
    data = dxa_xor_cycle(raw, fkey, uncomp_size) if fkey else raw
    if huff != DXA_SENTINEL64:
        pre_huff = press if press != DXA_SENTINEL64 else uncomp_size
        head_dec = _dxa_huffman_decode(data[:huff])
        mid_need = pre_huff - len(head_dec)
        if mid_need > 0:
            half = len(head_dec) // 2
            data = head_dec[:half] + data[huff:huff + mid_need] + head_dec[half:]
        else:
            data = head_dec
    if press != DXA_SENTINEL64:
        data = _dxa_lz_decode(data)
    return data


def _dxa_encode_name(name: bytes) -> bytes:
    if not name:
        return b'\0\0\0\0'
    upper = _dxa_upper_bytes(name)
    pn = (len(name) + 1 + 3) // 4
    pad = pn * 4
    return struct.pack('<HH', pn, 0) + upper.ljust(pad, b'\0') + name.ljust(pad, b'\0')


def dxa_write(path: Path, members, load, no_key=True, key_string=None):
    """Writes a DXArchive v8 (.wolf) file.
    members: [(raw_path_bytes, item)], load(item) -> bytes.
    Uses FLAG_NO_KEY + FLAG_NO_HEAD_PRESS by default so identical entries deduplicate and Vita skips XOR."""
    key_bytes = None if no_key else (key_string or DXA_KNOWN_KEYS[2])[:63]
    key = None if no_key else _dxa_key_create(key_bytes)
    root = {'name': b'', 'dirs': [], 'files': [], 'parent': None}
    for raw_path, item in members:
        parts = raw_path.split(b'/')
        node = root
        for seg in parts[:-1]:
            child = next((d for d in node['dirs'] if d['name'] == seg), None)
            if child is None:
                child = {'name': seg, 'dirs': [], 'files': [], 'parent': node}
                node['dirs'].append(child)
            node = child
        node['files'].append((parts[-1], item))

    dir_list = [root]
    i = 0
    while i < len(dir_list):
        dir_list.extend(dir_list[i]['dirs'])
        i += 1
    for idx, d in enumerate(dir_list):
        d['id'] = idx

    # Pre-build tables + write data in two passes (streaming data directly to disk after reserving header+tables).
    name_table = bytearray()
    file_table = bytearray()
    file_entries = []  # (ft_offset, name_bytes, dir_node, item)
    for d in dir_list:
        d['faddr'] = len(file_table)
        d['fnum'] = len(d['dirs']) + len(d['files'])
        for c in d['dirs']:
            na = len(name_table)
            name_table.extend(_dxa_encode_name(c['name']))
            file_table.extend(struct.pack('<2Q24x4Q', na, DXA_ATTR_DIR, c['id'] * DXA_DIR_SIZE, 0, DXA_SENTINEL64, DXA_SENTINEL64))
        for fname, item in d['files']:
            na = len(name_table)
            name_table.extend(_dxa_encode_name(fname))
            ft_off = len(file_table)
            file_table.extend(struct.pack('<2Q24x4Q', na, 0, 0, 0, DXA_SENTINEL64, DXA_SENTINEL64))
            file_entries.append((ft_off, fname, d, item))

    dir_table = bytearray()
    for d in dir_list:
        parent_addr = d['parent']['id'] * DXA_DIR_SIZE if d['parent'] is not None else DXA_SENTINEL64
        dir_table.extend(struct.pack('<4Q', 0, parent_addr, d['fnum'], d['faddr']))

    head_size = len(name_table) + len(file_table) + len(dir_table)
    file_start = len(name_table)
    dir_start = len(name_table) + len(file_table)
    name_start = DXA_HEAD_SIZE
    data_start = DXA_HEAD_SIZE + head_size

    def anc_upper(d):
        out = bytearray()
        cur = d
        while cur['parent'] is not None:
            out.extend(_dxa_upper_bytes(cur['name']))
            cur = cur['parent']
        return bytes(out)

    with path.open('wb') as f:
        f.write(b'\0' * data_start)
        cursor = 0
        seen = {}
        for ft_off, fname, d, item in file_entries:
            data = load(item)
            sz = len(data)
            if no_key:
                h = hashlib.sha256(data).digest()
                if h in seen:
                    daddr = seen[h]
                else:
                    daddr = cursor
                    f.write(data)
                    seen[h] = daddr
                    cursor += sz
            else:
                daddr = cursor
                fkey = _dxa_key_create(key_bytes + _dxa_upper_bytes(fname) + anc_upper(d))
                f.write(dxa_xor_cycle(data, fkey, sz))
                cursor += sz
            struct.pack_into('<2Q', file_table, ft_off + 40, daddr, sz)

        flags = DXA_FLAG_NO_HEAD_PRESS | (DXA_FLAG_NO_KEY if no_key else 0)
        head = b'DX' + struct.pack('<HI4QII16x', DXA_VERSION, head_size, data_start, name_start, file_start, dir_start, 0, flags)
        table_blob = bytes(name_table) + bytes(file_table) + bytes(dir_table)
        if key:
            table_blob = dxa_xor_cycle(table_blob, key, 0)
        f.seek(0)
        f.write(head)
        f.write(table_blob)

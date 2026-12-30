#!/usr/bin/env python3
"""Makes the ZIPs for web-test.mjs: zips.py OUT_FOLDER MV_GAME XP_GAME"""
import sys, zipfile
from pathlib import Path

out, mv, xp = map(Path, sys.argv[1:])
out.mkdir()


def pack(name, game, inside='', method=zipfile.ZIP_DEFLATED, **more):
    with zipfile.ZipFile(out / f'{name}.zip', 'w', method) as z:
        for f in sorted(p for p in game.rglob('*') if p.is_file()):
            info = zipfile.ZipInfo.from_file(f, inside + f.relative_to(game).as_posix())
            info.compress_type = method
            with z.open(info, 'w', **more) as d:
                d.write(f.read_bytes())


class Old(zipfile.ZipInfo):
    """Names in Shift-JIS, as Japanese Windows writes them, without saying so."""
    def _encodeFilenameFlags(self): return self.filename.encode('shift_jis'), self.flag_bits & ~0x800


pack(mv.name, mv, mv.name + '/')                      # the usual: the game folder inside, packed
pack(xp.name, xp, method=zipfile.ZIP_STORED)          # the files at the top, not packed
pack('zip64', xp, 'game/', force_zip64=True)
with zipfile.ZipFile(out / 'japanese.zip', 'w', zipfile.ZIP_DEFLATED) as z:
    for f in sorted(p for p in xp.rglob('*') if p.is_file()):
        z.writestr(Old(f.relative_to(xp).as_posix()), f.read_bytes(), zipfile.ZIP_DEFLATED)
    z.writestr(Old('Graphics/Pictures/夜の駅.txt'), 'x')
pack('bzip2', xp, method=zipfile.ZIP_BZIP2)
pack('many', mv, method=zipfile.ZIP_STORED)
with zipfile.ZipFile(out / 'many.zip', 'a') as z:     # 1,200 sounds, of which the first bytes are looked at
    for i in range(1200):
        z.writestr(f'audio/se/tick{i}.ogg', b'OggS' + bytes([i & 255]) * 3000, zipfile.ZIP_DEFLATED if i % 3 == 0 else zipfile.ZIP_STORED)
whole = (out / f'{mv.name}.zip').read_bytes()
(out / 'short.zip').write_bytes(whole[:len(whole) * 2 // 3])
good = bytearray((out / f'{xp.name}.zip').read_bytes())
with zipfile.ZipFile(out / f'{xp.name}.zip') as z:
    i = max(z.infolist(), key=lambda i: i.file_size)
good[i.header_offset + 30 + len(i.filename.encode()) + i.file_size // 2] ^= 255   # one wrong byte in a file
(out / 'broken.zip').write_bytes(good)
locked = bytearray((out / 'bzip2.zip').read_bytes())
at = locked.index(b'PK\x01\x02'); locked[at + 8] |= 1
(out / 'password.zip').write_bytes(locked)
(out / 'rar.zip').write_bytes(b'Rar!\x1a\x07\x01\x00' + bytes(100))
with zipfile.ZipFile(out / 'empty.zip', 'w'): pass
with zipfile.ZipFile(out / 'outside.zip', 'w') as z: z.writestr('../Game.ini', 'x')
with zipfile.ZipFile(out / 'nogame.zip', 'w') as z: z.writestr('Music/song.txt', 'x')

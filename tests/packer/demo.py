#!/usr/bin/env python3
"""Draws made-up games for the tests and screenshots of the packer's page: demo.py FOLDER
Everything in them is generated here."""
import io, json, math, os, subprocess, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/packer'))
import hrpack as H

out = Path(sys.argv[1])
rng = np.random.default_rng(11)
KEY = bytes(range(40, 56))

def png(im, **kw):
    b = io.BytesIO(); im.save(b, 'PNG', **kw); return b.getvalue()
def scene(w, h, hue, seed):
    """Hills at dusk with lanterns and paper grain."""
    r = np.random.default_rng(seed); y, x = np.mgrid[0:h, 0:w].astype(float)
    top, low = np.array([[28, 20, 58], [14, 34, 60], [52, 18, 40]][hue]), np.array([[226, 128, 90], [120, 170, 160], [240, 160, 90]][hue])
    a = top + (low - top) * (y / h)[..., None] ** 1.4
    stars = r.random((h, w)) > .9994; a[stars & (y < h * .5)] = 235
    for i in range(5):
        base = h * (.5 + .1 * i)
        line = base + sum(h * .05 / k * np.sin(x[0] / w * 6.28 * k * (1 + i * .4) + r.random() * 6) for k in (1, 2, 5))
        a = np.where((y > line)[..., None], np.array([44, 34, 62]) * (1 - i * .17) + np.array([10, 30, 14]) * i * .25, a)
    im = Image.fromarray(np.clip(a + r.normal(0, 4, (h, w, 1)), 0, 255).astype(np.uint8)).convert('RGBA')
    glow = Image.new('RGBA', (w, h)); d, e = ImageDraw.Draw(glow), ImageDraw.Draw(im)
    spots = [(int(r.uniform(.05, .95) * w), int(r.uniform(.15, .8) * h), int(r.uniform(9, 24))) for _ in range(16)]
    for cx, cy, s in spots: d.ellipse((cx - 3 * s, cy - 3 * s, cx + 3 * s, cy + 3 * s), fill=(255, 176, 84, 90))
    im.alpha_composite(glow.filter(ImageFilter.GaussianBlur(16)))
    e = ImageDraw.Draw(im)
    for cx, cy, s in spots:
        e.rounded_rectangle((cx - s, cy - 1.3 * s, cx + s, cy + 1.3 * s), s * .6, fill=(255, 206, 122, 255), outline=(120, 40, 34, 255), width=2)
        for k in (-.5, 0, .5): e.line((cx + k * s, cy - 1.2 * s, cx + k * s, cy + 1.2 * s), fill=(214, 120, 66, 255))
    return im
def sheet(cell, cols, rows):
    im = Image.new('RGBA', (cell * cols, cell * rows)); d = ImageDraw.Draw(im)
    for j in range(rows):
        for i in range(cols):
            c = tuple(int(v) for v in rng.integers(40, 220, 3)); x, y = i * cell, j * cell
            d.ellipse((x + 6, y + 4, x + cell - 6, y + cell - 14), fill=(*c, 255)); d.rectangle((x + 12, y + cell - 18, x + cell - 12, y + cell - 4), fill=(*[v // 2 for v in c], 255))
    return im
def music(seconds, tags):
    p = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', f'aevalsrc=0.3*sin(330*t*2*PI*(1+0.2*sin(t)))+0.2*sin(220*2*PI*t)+0.05*random(0)|0.3*sin(440*2*PI*t)+0.05*random(1):s=44100:d={seconds}',
                        *sum((['-metadata', t] for t in tags), []), '-c:a', 'libvorbis', '-q:a', '7', '-f', 'ogg', '-'], capture_output=True, check=True)
    return p.stdout
def put(p, data):
    p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(data)

flat = Image.new('RGBA', (400, 400), (0, 0, 0, 255)); ImageDraw.Draw(flat).rectangle((90, 60, 200, 300), fill=(255, 0, 0, 255))
song = music(12, ['LOOPSTART=44100', 'LOOPLENGTH=400000', 'TITLE=Lantern Road'])

# ---- MV, encrypted pictures and music, with the PC player around it ----
root = out / 'Paper Lanterns'; www = root / 'www'
pic = lambda rel, data: put(www / rel, H.mv_close(data, H.HEADER, KEY))
for i in range(12): pic(f'img/pictures/Road{i + 1}.rpgmvp', png(scene(1280, 720, i % 3, i)))
for i in range(3): pic(f'img/parallaxes/Hills{i + 1}.rpgmvp', png(scene(1536, 864, i, 40 + i)))
pic('img/pictures/Zoomed.rpgmvp', png(scene(1280, 720, 1, 77))); pic('img/pictures/Mask.rpgmvp', png(flat)); pic('img/pictures/RoadCopy.rpgmvp', png(scene(1280, 720, 0, 0)))
pic('img/tilesets/Village.rpgmvp', png(sheet(48, 16, 16))); pic('img/characters/People.rpgmvp', png(sheet(48, 12, 8))); pic('img/titles1/Lanterns.rpgmvp', png(scene(1280, 720, 0, 99)))
put(www / 'img/pictures/Flicker.png', png(sheet(64, 4, 4), save_all=True, append_images=[sheet(64, 4, 4), sheet(64, 4, 4)], duration=80))
pic('audio/bgm/Road.rpgmvo', song); pic('audio/bgm/Road.rpgmvm', b'the same in another format' * 9000); put(www / 'audio/bgm/Untagged.ogg', music(7, []))
put(www / 'index.html', b'<html></html>'); put(www / 'js/rpg_core.js', b'// core\n' * 20000); put(www / 'fonts/gamefont.css', b'css')
put(www / 'js/plugins.js', ('var $plugins =\n' + json.dumps([{'name': 'Screen', 'status': True, 'parameters': {'Screen Width': '1280', 'Screen Height': '720'}},
    {'name': 'ApngPicture', 'status': True, 'parameters': {'PictureList': json.dumps([json.dumps({'FileName': n, 'LoopTimes': '0'}) for n in ('Flicker', 'Road5')])}}]) + ';\n').encode())
put(www / 'data/System.json', json.dumps({'gameTitle': 'Paper Lanterns', 'hasEncryptedImages': True, 'encryptionKey': KEY.hex()}).encode())
show = {'code': 231, 'indent': 0, 'parameters': [1, 'Zoomed', 0, 0, 0, 0, 160, 160, 255, 0]}
for m in range(1, 30): put(www / f'data/Map{m:03}.json', json.dumps({'data': rng.integers(0, 3000, 4000).tolist(), 'events': [None, {'pages': [{'list': [show] * m}]}]}).encode())
put(www / 'data/CommonEvents.json', json.dumps([{'id': i, 'name': f'Event {i * 7919 % 100003}', 'list': [show]} for i in range(6000)]).encode())
put(www / 'save/file1.rpgsave', b'a saved game'); put(root / 'Shop page.url', b'[InternetShortcut]\r\n'); put(www / 'img/Thumbs.db', b'x' * 5000)
for n in ('nw.dll', 'Game.exe', 'icudtl.dat', 'locales/en-US.pak'): put(root / n, os.urandom(2_500_000))

put(www / 'js/plugins/Screen.js', b'// screen\n' * 9000); put(www / 'data/text/road.dat', os.urandom(700)); put(root / 'data/text/road.dat', (www / 'data/text/road.dat').read_bytes())
put(www / 'audio/se/Bell.mp3', b'ID3' + os.urandom(5000)); put(www / 'audio/se/Odd.ogg', b'ID3' + os.urandom(5000)); put(www / 'movies/Intro.webm', os.urandom(5000))

# ---- XP: a version 1 archive, a renamed ini, tilesets that stay PNG ----
xp = out / 'Lantern Keeper'
files = {f'Graphics/Pictures/Hill{i}.png': png(scene(640, 480, i % 3, 60 + i)) for i in range(8)}
files |= {'Graphics/Tilesets/Village.png': png(sheet(32, 8, 40)), 'Graphics/Characters/Keeper.png': png(sheet(32, 4, 4)), 'Graphics/Titles/Night.png': png(scene(640, 480, 0, 90)),
          'Data/Scripts.rxdata': b'\x04\x08[\x00' + os.urandom(9000), 'Data/Map001.rxdata': b'\x04\x08o' + b'tiles' * 4000}
xp.mkdir(parents=True)
H.rgss_write(xp / 'Keeper.rgssad', 1, [(n.replace('/', '\\').encode(), n) for n in files], files.get)
put(xp / 'Keeper.ini', b'[Game]\r\nLibrary=RGSS104E.dll\r\nScripts=Data\\Scripts.rxdata\r\nTitle=Lantern Keeper\r\n')
put(xp / 'Audio/BGM/Road.ogg', song); put(xp / 'Audio/BGM/Night title.ogg', song); put(xp / 'Audio/SE/Bell.wav', b'RIFF' + os.urandom(300000)); put(xp / 'Audio/SE/Bell2.wav', (xp / 'Audio/SE/Bell.wav').read_bytes())
import os
put(xp / 'PBS/Items.txt', b'older\n' * 9); os.utime(xp / 'PBS/Items.txt', (1e9, 1e9))   # Linux only: two names that differ in capitals; the newest counts
put(xp / 'Graphics/Icons/lamp.png', png(sheet(32, 4, 4))); put(xp / 'PBS/items.txt', b'item\n' * 9000); put(xp / 'Tools/deep/tool.exe', b'program'); put(xp / 'Data/System.rxdata', b'\x04\x08[\x06"\x0eRoad' + b'"\x09Road'); put(xp / 'Save01.rxdata', b'a saved game'); put(xp / 'Keeper.exe', os.urandom(90000)); put(xp / 'Fonts/readme.txt', b'')
put(out / 'Holiday photos/beach.png', png(scene(300, 200, 1, 5)))

# ---- a folder with more of them, sorted by engine: VX, VX Ace and MZ, and some that cannot be packed ----
lib = out / 'Library'
def rgss(root, version, ext, data, dll, title, n, seed):
    files = {f'Graphics/Pictures/View{i}.png': png(scene(544, 416, i % 3, seed + i)) for i in range(n)}
    files |= {'Graphics/Characters/Crew.png': png(sheet(32, 12, 8)), f'Data/Scripts.{data}': b'\x04\x08[\x00' + os.urandom(3000), f'Data/Map001.{data}': b'\x04\x08o' + b'waves' * 3000}
    root.mkdir(parents=True)
    H.rgss_write(root / f'Game.{ext}', version, [(k.replace('/', '\\').encode(), k) for k in files], files.get)
    put(root / 'Game.ini', f'[Game]\r\nLibrary={dll}\r\nScripts=Data\\Scripts.{data}\r\nTitle={title}\r\n'.encode()); put(root / 'Audio/BGM/Harbour.ogg', song)
rgss(lib / 'VX/Snow Line', 1, 'rgss2a', 'rvdata', 'RGSS202E.dll', 'Snow Line', 5, 200)
rgss(lib / 'VX Ace/Night Ferry', 3, 'rgss3a', 'rvdata2', 'RGSS301.dll', 'Night Ferry', 6, 300)
def web(root, core, n, seed, size):
    put(root / 'index.html', b'<html></html>'); put(root / f'js/{core}', b'// core\n' * 9000); put(root / 'js/plugins.js', b'var $plugins =\n[];\n')
    put(root / 'data/System.json', json.dumps({'gameTitle': root.name, 'advanced': {'screenWidth': size[0], 'screenHeight': size[1]}}).encode())
    for m in range(1, 9): put(root / f'data/Map{m:03}.json', json.dumps({'data': rng.integers(0, 3000, 3000).tolist(), 'events': []}).encode())
    for i in range(n): put(root / f'img/pictures/Shore{i}.png', png(scene(*size, i % 3, seed + i)))
    put(root / 'img/characters/Crew.png', png(sheet(48, 12, 8))); put(root / 'audio/bgm/Harbour.ogg', song); put(root / 'save/file1.rmmzsave', b'a saved game')
web(lib / 'MZ/Tide Clock', 'rmmz_core.js', 5, 400, (1104, 624))
web(lib / 'MV/Paper Lanterns', 'rpg_core.js', 3, 500, (816, 624))        # the same folder name as another game
bad = lib / 'XP/Broken Compass'; bad.mkdir(parents=True)
(bad / 'Game.rgssad').write_bytes((xp / 'Keeper.rgssad').read_bytes()[:700_001]); put(bad / 'Game.ini', b'[Game]\r\nLibrary=RGSS104E.dll\r\nScripts=Data\\Scripts.rxdata\r\n')
put(lib / 'MV/Half Moon/index.html', b'<html></html>'); put(lib / 'MV/Half Moon/js/rpg_core.js', b'// core')
put(lib / 'Old ones/Tin Soldier/RPG_RT.ldb', b'x' * 900); put(lib / 'Old ones/Tin Soldier/RPG_RT.ini', b'[RPG_RT]')
put(lib / 'Music/Harbour.ogg', song)
put(lib / 'Old ones/Glass Wing/resources/app.asar', b'x' * 900)
# A JPEG with a PNG's name, plain enough to be smaller as lossless WebP: it has to stay as it is without loss.
j = io.BytesIO(); Image.new('RGB', (512, 512), (110, 14, 36)).save(j, 'JPEG', quality=95); put(lib / 'VX/Snow Line/Graphics/System/Paper.png', j.getvalue())

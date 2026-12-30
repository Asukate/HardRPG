"""Builds small games, packs them, and reads the copies back (called by run.sh)."""
import argparse, hashlib, io, json, os, shutil, signal, struct, subprocess, sys, time
from pathlib import Path
import numpy as np
from PIL import Image

work = Path(sys.argv[1])
repo = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(repo / 'tools/packer'))
import hrpack as H

rng = np.random.default_rng(3)
def photo(w, h, soft=False, holes=False):
    y, x = np.mgrid[0:h, 0:w].astype(float)
    a = np.zeros((h, w, 4), np.uint8)
    for k in range(3):
        a[..., k] = np.clip(128 + 90 * np.sin(x / (40 + 9 * k)) * np.cos(y / (31 + 5 * k)) + rng.normal(0, 3, (h, w)), 0, 255)
    r = np.hypot(x - w / 2, y - h / 2) / (min(w, h) / 2)
    a[..., 3] = np.clip(400 * (1 - r), 0, 255) if soft else np.where(r < .9, 255, 0) if holes else 255
    return a
def png(a):
    b = io.BytesIO(); Image.fromarray(a).save(b, 'PNG'); return b.getvalue()
flat = np.zeros((300, 300, 4), np.uint8); flat[..., 3] = 255; flat[100:200, 50:90, 0] = 200

def tree(p):
    return {f.relative_to(p).as_posix(): (hashlib.sha256(f.read_bytes()).hexdigest(), f.stat().st_mtime_ns) for f in sorted(p.rglob('*')) if f.is_file()}
def pack(src, dst, *args, ok=True):
    p = subprocess.run([sys.executable, repo / 'tools/packer/hrpack.py', src, dst, *args], capture_output=True, text=True)
    assert (p.returncode == 0) == ok, p.stdout + p.stderr
    return p.stdout + p.stderr
def reader(game, *args):
    p = subprocess.run([work / 'reader', game, *args], capture_output=True, text=True)
    assert p.returncode == 0, p.stdout + p.stderr
    return p.stdout

pictures = {
    'img/pictures/Wide.png': photo(1280, 720), 'img/pictures/soft.png': photo(1280, 720, soft=True), 'img/pictures/zoomed.png': photo(1280, 720),
    'img/pictures/huge.png': photo(2600, 1800, holes=True), 'img/tilesets/Outside.png': photo(768, 768, holes=True),
    'img/characters/Hero.png': photo(576, 384, holes=True), 'img/pictures/mask.png': flat, 'img/pictures/tiny.png': photo(60, 50, soft=True),
    'img/odd/one.png': photo(131, 257, soft=True), 'img/titles1/Title.png': photo(1280, 720)}

def mv_game(root, encrypted):
    key = bytes(range(16)); www = root / 'www'
    def put(rel, data):
        p = www / rel; p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(data)
    for rel, a in pictures.items():
        d = png(a)
        put(rel.replace('.png', '.rpgmvp') if encrypted else rel, H.mv_close(d, H.HEADER, key) if encrypted else d)
    frames = [Image.fromarray(photo(300, 300)) for _ in range(3)]
    moving = io.BytesIO(); frames[0].save(moving, 'PNG', save_all=True, append_images=frames[1:], duration=100)
    put('img/pictures/moving.png', moving.getvalue())
    put('img/pictures/copy.png', png(pictures['img/pictures/Wide.png']))
    put('index.html', b'<html></html>'); put('js/rpg_core.js', b'// core'); put('js/plugins.js',
        ('var $plugins =\n[{"name":"YEP_CoreEngine","status":true,"parameters":{"Screen Width":"1280","Screen Height":"720"}},' + json.dumps({'name': 'ApngPicture', 'status': True, 'parameters': {'PictureList': json.dumps([json.dumps({'FileName': 'soft'})])}}) + '];\n').encode())
    put('data/System.json', json.dumps({'gameTitle': 'Test', 'encryptionKey': key.hex()}).encode())
    show = {'code': 231, 'indent': 0, 'parameters': [1, 'zoomed', 0, 0, 0, 0, 150, 150, 255, 0]}
    put('data/Map001.json', json.dumps({'events': [None, {'pages': [{'list': [show] * 200}]}]}).encode())
    put('data/CommonEvents.json', json.dumps([{'id': i, 'name': hashlib.md5(b'%d' % i).hexdigest(), 'list': [show]} for i in range(4000)]).encode())
    put('audio/bgm/Field.ogg', b'OggS not really'); put('audio/bgm/Field.m4a', b'twin'); put('audio/bgm/Only.m4a', b'only copy')
    put('save/file1.rpgsave', b'saved'); put('fonts/gamefont.css', b'css')
    for n in ('nw.dll', 'Game.exe', 'Game.exe.bak', 'dxil.dll', 'dxcompiler.dll', 'icudtl.dat'): (root / n).write_bytes(b'player' * 1000)
    (root / 'locales').mkdir(); (root / 'locales/en-US.pak').write_bytes(b'x' * 999)
    return www

for encrypted in (False, True):
    src = work / f'game{encrypted:d}'
    www = mv_game(src, encrypted)
    before = tree(src)
    for mode in H.MODES:
        dst = work / f'out{encrypted:d}' / mode
        dst.parent.mkdir(exist_ok=True)
        log = pack(src, dst, '--pictures', mode)
        out = dst / 'www'
        have = {f.relative_to(dst).as_posix() for f in dst.rglob('*') if f.is_file()}
        assert not any(n.endswith(('.dll', '.exe', '.bak', '.dat')) or 'locales' in n for n in have)
        assert 'www/audio/bgm/Field.m4a' not in have and {'www/audio/bgm/Only.m4a', 'www/save/file1.rpgsave', 'www/data/System.json', 'www/hardrpg.pak', 'www/hardrpg.p00'} <= have
        info = json.loads((out / 'hardrpg-packed.json').read_text())
        assert info['screen'] == [1280, 720] and info['after'] < info['before']
        with (work / 'files.txt').open('w') as f:
            for rel in ('img/pictures/moving.png', 'data/Map001.json', 'data/CommonEvents.json', 'data/System.json', 'save/file1.rpgsave', 'js/rpg_core.js'):
                f.write(f'{rel}\t{www / rel}\n')
        reader(out, 'files', work / 'files.txt')
        if not encrypted:
            with (work / 'pics.txt').open('w') as f:
                for i, (rel, a) in enumerate(pictures.items()):
                    (work / f'{i}.rgba').write_bytes(a.tobytes()); f.write(f'{rel}\t{work}/{i}.rgba\t{(www / rel).stat().st_size}\n')
            text = reader(out, 'pictures', work / 'pics.txt')
            line = {l.split()[0]: l for l in text.splitlines()}
            for exact in ('img/pictures/mask.png', 'img/pictures/tiny.png', 'img/titles1/Title.png'):
                assert 'format=0' in line[exact], line[exact]
            # A plugin decodes this one itself: still the same PNG.
            g = H.Game(src); f = next(f for f in H.Packer(g, argparse.Namespace(pictures=mode, full_size=False, sound='keep')).sources()[0] if f[0].endswith('soft.png') or 'soft.' in f[0])
            assert H.Packer(g, argparse.Namespace(pictures=mode, full_size=False, sound='keep')).convert(f[0], (src / f[0]).read_bytes())[1] == 'original'
            if mode == 'lossless':
                assert all('format=0' in line[r] and 'psnr=99.0' in line[r] for r in pictures)
            else:
                assert f"stored={'1280x720' if mode == 'balanced' else '960x540'}" in line['img/pictures/Wide.png'] and 'stored=1280x720' in line['img/pictures/zoomed.png'], text
                assert 'stored=768x768' in line['img/tilesets/Outside.png']
            print(f'  {mode}: ' + ', '.join(sorted({l.split()[1] for l in line.values() if 'format' in l})))
            if mode == 'small': reader(out, 'misc')
        else:
            # Still wrapped the way the game's own decrypter expects.
            rows, load = H.container_read(out)
            d = load(rows[H.fnv('img/pictures/Wide.rpgmvp')])
            inner, header = H.mv_open(d, bytes(range(16)))
            assert header == H.HEADER and (inner[:4] == b'HPIC') == (mode != 'lossless')
    assert tree(src) == before, 'the original changed'

# Left out on request: saved games and named folders, but not a picture folder called save.
(src := work / 'game0'); extra = {'save/extra9.rpgsave': 1, 'mods/a.txt': 1, 'img/save/pic.txt': 0}
home = next(p.parent for p in src.rglob('index.html')); made = []
for n in extra: (home / n).parent.mkdir(parents=True, exist_ok=True); (home / n).write_bytes(b'x'); made.append(home / n)
pack(src, work / 'part', '--no-saves', '--leave-out', '*mods/*')
left = json.loads(next((work / 'part').rglob('hardrpg-packed.json')).read_text())['left_out_files']
assert all(any(l.endswith(n) for l in left) == bool(v) for n, v in extra.items()), left
for f in made: f.unlink()
(home / 'mods').rmdir(); (home / 'img/save').rmdir()

# One kind of picture packed again from an earlier copy: the same as packing everything with those settings.
src = work / 'game0'; rule = ('--pictures', 'balanced', '--pictures-for', '*pictures/*=lossless')
pack(src, work / 'first', '--pictures', 'balanced', '--list'); pack(src, work / 'whole', *rule)
said = pack(src, work / 'part2', *rule, '--from', str(work / 'first'), '--list')
bare = lambda d: {k: v[0] for k, v in tree(work / d).items() if not k.endswith('hardrpg-packed.json')}
assert bare('part2') == bare('whole') != bare('first')
rows = lambda d: {r['id']: r for r in json.loads((work / (d + '.files.json')).read_text())['files']}
changed = [k for k, r in rows('part2').items() if r != rows('first')[k]]
assert changed and all('pictures/' in k.lower() for k in changed), changed

# --recheck: pictures whose colour is off are packed again; here nothing is, then (with a limit nothing passes) everything lossy.
said = pack(src, work / 'part3', '--pictures', 'balanced', '--from', str(work / 'first'), '--recheck')
assert 'for their colour' not in said and bare('part3') == bare('first')
said = subprocess.run([sys.executable, '-c', 'import sys, hrpack; hrpack.TINT = -9; sys.exit(hrpack.main())', src, work / 'part4', '--pictures', 'balanced', '--from', work / 'first', '--recheck'],
                      capture_output=True, text=True, env={**os.environ, 'PYTHONPATH': str(repo / 'tools/packer')})
assert said.returncode == 0 and 'for their colour' in said.stdout and bare('part4') == bare('first'), said.stdout + said.stderr

# Refusals: an existing folder, a folder inside the game, not a game.
src = work / 'game0'
pack(src, work / 'out0/same', ok=False); pack(src, src / 'packed', ok=False); (work / 'empty').mkdir(); pack(work / 'empty', work / 'x', ok=False)

# Killed in the middle, then run again: same result as in one go, and nothing half-done under the final name.
dst = work / 'again'
for wait in (0.6, 1.0, 1.5):
    p = subprocess.Popen([sys.executable, repo / 'tools/packer/hrpack.py', src, dst, '--pictures', 'small', '--jobs', '1'], stdout=subprocess.DEVNULL, start_new_session=True)
    time.sleep(wait); os.killpg(p.pid, signal.SIGKILL); p.wait()
    if dst.exists(): break
pack(src, dst, '--pictures', 'small') if not dst.exists() else None
strip = lambda t: {k: v[0] for k, v in t.items() if not k.endswith('hardrpg-packed.json')}
mine, clean = strip(tree(dst)), strip(tree(work / 'out0/small'))
assert mine == clean and not dst.with_name('again.packing').exists()

def held(home):
    rows, load = H.container_read(home)
    return {n: load(rows[H.fnv(n)]) for n in H.container_names(home)}

# What stays a file of its own, what goes into the container unchanged, and an earlier copy turned into the same thing.
words = lambda *names: b'\x04\x08[' + b''.join(b'"' + bytes([len(n.encode()) + 5]) + n.encode() for n in names)
own = {'Game.ini': b'[Game]\nLibrary=RGSS104E.dll\nTitle=T\n', 'Game.exe': b'exe', 'System/RGSS104E.dll': b'dll', 'Data/System.rxdata': words('Opening', 'Fight'), 'Data/Scripts.rxdata': b'x' * 90000,
       'Audio/BGM/Opening.ogg': b'OggS1', 'Audio/BGM/Fight.mid': b'MThd', 'Audio/BGM/My Title.mp3': b'ID3', 'Graphics/Titles/Night.png': png(photo(64, 64)), 'Graphics/Pictures/Title2.png': png(photo(64, 48)),
       'Fonts/A.ttf': b'font', 'Movies/Intro.ogv': b'OggS2', 'Save01.rxdata': b'saved', 'UserData/a.txt': b'mine', 'mkxp/a.rb': b'1', 'loose.txt': b'top'}
packed = {'Data/Map001.rxdata': b'tiles' * 90000, 'Data/Scripts/001/A.rb': b'puts 1', 'Data/Scripts/001/empty.rb': b'', 'Audio/BGM/Road.mp3': b'ID3x' * 9, 'Audio/SE/Fight.wav': b'RIFF' * 9000,
          'Graphics/Icons/é.png': png(photo(16, 16)), 'PBS/types.txt': b'text' * 999, 'Tools/git/bin/git.exe': b'program', 'Audio/SE/Again.wav': b'RIFF' * 9000}
src = work / 'few'
for n, d in {**own, **packed}.items(): (src / n).parent.mkdir(parents=True, exist_ok=True); (src / n).write_bytes(d)
pack(src, work / 'few-new', '--pictures', 'lossless'); pack(src, work / 'few-old', '--pictures', 'lossless', '--loose-files')
there = {p.relative_to(work / 'few-new').as_posix() for p in (work / 'few-new').rglob('*') if p.is_file()}
assert there == {*own, 'hardrpg.pak', 'hardrpg.p00', 'hardrpg-packed.json'}, there ^ {*own}
now = held(work / 'few-new')
assert set(now) == set(packed) and all(now[n] == d for n, d in packed.items() if not n.endswith('.png'))
rows, _ = H.container_read(work / 'few-new')
assert all(a == b for _, a, b in rows.values()) and rows[H.fnv('Audio/SE/Again.wav')] == rows[H.fnv('Audio/SE/Fight.wav')], 'stored as they are, equal ones once'
bundle = lambda old, new: subprocess.run([sys.executable, repo / 'tools/packer/bundle.py', old, new], check=True, capture_output=True)
bundle(work / 'few-old', work / 'few-made')
assert H.container_sizes_read(work / 'few-made') is None
subprocess.run([sys.executable, repo / 'tools/packer/sizes.py', work / 'few-made', work / 'few-sized', src], check=True, capture_output=True)
bundle(work / 'few-sized', work / 'few-again')
assert bare('few-sized') == bare('few-new') == bare('few-again') != bare('few-old')
was, near = H.container_sizes_read(work / 'few-new')
assert all(was[H.fnv(n)] == len(d) for n, d in packed.items())
new = {n: (work / 'few-new' / n).stat().st_size for n in own}
assert near == {H.fnv(n): (new[n], len(d)) for n, d in own.items() if new[n] != len(d)}

src = work / 'fewmv'; www = src / 'www'
files = {'index.html': b'', 'js/rpg_core.js': b'core', 'js/libs/pixi.js': b'pixi', 'js/plugins.js': b'var $plugins = [];', 'js/plugins/A.js': b'plugin();' * 99, 'data/System.json': json.dumps({'titleBgm': {'name': 'Theme'}, 'title1Name': 'T'}).encode(),
         'data/Map001.json': b'[1,2]' * 999, 'data/text/a.kel': os.urandom(999), 'audio/bgm/Theme.ogg': b'OggSt', 'audio/bgm/Road.ogg': b'OggS' + bytes(200000), 'audio/se/notogg.ogg': b'ID3 an MP3', 'audio/se/b.mp3': b'ID3 b',
         'audio/se/c.m4a': b'....ftyp', 'movies/a.webm': b'webm', 'fonts/a.ttf': b'ttf', 'fonts/gamefont.css': b'css', 'save/global.rpgsave': b's', 'icon/icon.png': png(photo(16, 16)), 'img/titles1/T.png': png(photo(32, 32)),
         'img/titles2/Other.png': png(photo(32, 32)), 'audio/me/Locked.rpgmvo': H.HEADER + bytes(28) + b'\1vorbis' + bytes(999), 'audio/me/Locked2.rpgmvo': H.HEADER + bytes(999),
         'img/system/x.webm': b'webm'}
for n, d in files.items(): (www / n).parent.mkdir(parents=True, exist_ok=True); (www / n).write_bytes(d)
for n in ('data/text/a.kel', 'data/Map001.json'): (src / n).parent.mkdir(parents=True, exist_ok=True); (src / n).write_bytes(files[n])
(src / 'data/other.json').write_bytes(b'{}')
pack(src, work / 'fewmv-new', '--pictures', 'lossless'); pack(src, work / 'fewmv-old', '--pictures', 'lossless', '--loose-files'); bundle(work / 'fewmv-old', work / 'fewmv-made')
now = held(work / 'fewmv-new/www')
assert set(now) == {'js/plugins/A.js', 'data/Map001.json', 'data/text/a.kel', 'audio/bgm/Road.ogg', 'audio/se/b.mp3', 'img/titles2/Other.png', 'audio/me/Locked.rpgmvo'} and all(now[n] == files[n] for n in now if not n.endswith('.png')), set(now)
rows, _ = H.container_read(work / 'fewmv-new/www'); at, size, raw = rows[H.fnv('audio/bgm/Road.ogg')]
assert size == raw and rows[H.fnv('js/plugins/A.js')][1] < len(files['js/plugins/A.js'])
assert (work / 'fewmv-new/data/other.json').exists() and not (work / 'fewmv-new/data/text').exists()
assert bare('fewmv-made') == bare('fewmv-new') != bare('fewmv-old')

# RGSS: loose XP game, version 1 and version 3 archives.
import zstandard  # noqa: F401  (the packer needs it)
members = [(b'Graphics\\Pictures\\Wide.png', png(photo(640, 480))), (b'Graphics\\Characters\\Hero.png', png(photo(128, 192, holes=True))),
           (b'Graphics\\Tilesets\\Out.png', png(photo(256, 512))), (b'Graphics\\Pictures\\Copy.png', None), (b'Data\\Scripts.rvdata2', os.urandom(70001)), ('Audio\\BGM\\街.ogg'.encode(), b'OggSxx')]
members[3] = (members[3][0], members[0][1])
for version, name in ((1, 'Game.rgssad'), (3, 'Game.rgss3a')):
    src = work / f'rgss{version}'; src.mkdir()
    (src / ('Game.ini' if version == 1 else 'My Game.ini')).write_text('[Game]\nLibrary=RGSS301.dll\nTitle=T\n'); (src / 'Game.exe').write_bytes(b'exe')
    H.rgss_write(src / name, version, members, lambda d: d)
    (src / 'Graphics/Pictures').mkdir(parents=True); (src / 'Graphics/Pictures/loose.png').write_bytes(members[0][1])
    v, got = H.rgss_members(src / name)
    assert v == version and [g[0] for g in got] == [m[0] for m in members]
    before = tree(src)
    for mode in H.MODES:
        dst = work / f'rgssout{version}{mode}'
        pack(src, dst, '--pictures', mode)
        raw = (dst / name).read_bytes(); v, new = H.rgss_members(dst / name)
        body = {n: H.rgss_crypt(raw[o:o + s], k) for n, o, s, k in new}
        assert [n[0] for n in new] == [m[0] for m in members] and body[members[4][0]] == members[4][1] and body[members[5][0]] == b'OggSxx'
        assert body[members[2][0]] == members[2][1], 'tilesets stay PNG'
        want = b'RIFF' if mode == 'lossless' else b'HPIC'
        assert body[members[0][0]][:4] == want and held(dst)['Graphics/Pictures/loose.png'][:4] == want and not (dst / 'Graphics/Pictures').exists()
        assert (dst / 'Game.exe').exists()
        if version == 3: assert new[0][1] == new[3][1], 'equal pictures share one copy'
    assert tree(src) == before

# Sound: length, rate and loop tags stay; short effects are left alone.
if shutil.which('ffmpeg'):
    t = np.arange(44100 * 12) / 44100
    pcm = (np.stack([np.sin(t * 2 * np.pi * f) * .3 + rng.normal(0, .1, len(t)) for f in (220, 331)], 1) * 32767).clip(-32767, 32767).astype('<i2')
    def ogg(p, seconds):
        subprocess.run(['ffmpeg', '-v', 'error', '-f', 's16le', '-ar', '44100', '-ac', '2', '-i', '-', '-metadata:s:a:0', 'LOOPSTART=44100', '-metadata:s:a:0', 'LOOPLENGTH=400000',
                        '-c:a', 'libvorbis', '-q:a', '8', p], input=pcm[:44100 * seconds].tobytes(), check=True)
        return p.read_bytes()
    a = ogg(work / 'a.ogg', 12); b = H.smaller_ogg(a)
    assert b and len(b) < len(a) * .7 and H.ogg_info(a)[:2] == H.ogg_info(b)[:2] == (44100, 44100 * 12)
    assert b'LOOPSTART=44100' in b and b'LOOPLENGTH=400000' in b
    assert H.smaller_ogg(ogg(work / 'b.ogg', 2)) is None
print('game packer: all checks passed')

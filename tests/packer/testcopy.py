"""Tests of tools/packer/testcopy.py with a made-up MZ game: python3 tests/packer/testcopy.py WORK_FOLDER"""
import io, json, re, struct, subprocess, sys
from pathlib import Path
import numpy as np
from PIL import Image
root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / 'tools/packer'))
import hrpack
work = Path(sys.argv[1]).resolve(); src = work / 'Test Game'
KEY = bytes(range(16))
rng = np.random.default_rng(1)

def put(rel, data):
    p = src / 'www' / rel; p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(data if isinstance(data, bytes) else json.dumps(data).encode())
def art(w=64, h=48):
    a = np.kron(rng.integers(0, 255, (h // 8, w // 8, 4), np.uint8), np.ones((8, 8, 1), np.uint8))
    b = io.BytesIO(); Image.fromarray(a).save(b, 'PNG'); return b.getvalue()
lock = lambda d: hrpack.HEADER + bytes(x ^ y for x, y in zip(d, KEY)) + d[16:]
def tone(t, rate=44100):
    f = work / 't.ogg'
    subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y', '-f', 'lavfi', '-i', f'sine=r={rate}:d={t}', '-c:a', 'libvorbis', f], check=True); return f.read_bytes()

go = lambda m: {'code': 201, 'parameters': [0, m, 1, 1, 0, 0]}
show = lambda n: {'code': 231, 'parameters': [1, n, 0, 0, 0, 0, 100, 100, 255, 0]}
game = lambda *c: {'tilesetId': 1, 'events': [None, {'pages': [{'list': list(c), 'image': {'characterName': 'Hero'}}]}]}
put('index.html', b'<html></html>'); put('js/rmmz_core.js', b'// core'); put('js/plugins/P.js', b"ImageManager.loadFace('door_' + n);")
put('js/plugins.js', b'var $plugins = [];')
put('data/System.json', {'encryptionKey': KEY.hex(), 'startMapId': 1, 'title1Name': 'Castle', 'title2Name': ''})
put('data/Map001.json', game(go(2), show('Near'))); put('data/Map002.json', game(go(3))); put('data/Map003.json', game(show('Far'), show('Near')))
put('data/Tilesets.json', [None, {'tilesetNames': ['Inside']}]); put('data/Animations.json', [None, {'animation1Name': 'Fire', 'animation1Hue': 90}])
put('data/Enemies.json', [None])
pictures = {n: art() for n in ('img/tilesets/Inside', 'img/tilesets/Unused', 'img/characters/Hero', 'img/faces/door_3', 'img/titles1/Castle',
            'img/titles1/Other', 'img/pictures/Near', 'img/pictures/Far', 'img/pictures/Unnamed', 'img/animations/Fire')}
for n, d in pictures.items(): put(n + '.png', d)
put('img/pictures/Locked.png_', lock(pictures['img/pictures/Near']))
jpeg = io.BytesIO(); Image.new('RGB', (64, 48), (200, 90, 10)).save(jpeg, 'JPEG'); put('img/pictures/Photo.png', jpeg.getvalue())
put('img/tilesets/Inside.txt', b'1'); put('img/pictures/Near.psd', b'x'); put('effects/E.efkefc', rng.bytes(500)); put('fonts/f.woff', b'font')
bgm, se = tone(9), tone(.4)
put('audio/bgm/Song.ogg_', lock(bgm)); put('audio/se/Hit.ogg', se); put('audio/se/Hit.m4a', b'm4a')
subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y', '-f', 'lavfi', '-i', 'testsrc=s=320x240:d=1', '-c:v', 'libvpx', work / 'm.webm'], check=True)
for m in ('intro', 'end'): put(f'movies/{m}.webm', (work / 'm.webm').read_bytes())
(src / 'nw.dll').write_bytes(b'x' * 5000)
(src / 'Extras').mkdir(); (src / 'Extras/Song.wav').write_bytes(b'x' * 5000)

def copy(name, *options, ok=True):
    r = subprocess.run([sys.executable, root / 'tools/packer/testcopy.py', src, work / name, *(options if '--pictures' in options else ('--pictures', 'lossless', *options))], capture_output=True, text=True)
    assert (r.returncode == 0) == ok, r.stdout + r.stderr
    if not ok: return r.stderr
    www = work / name / 'www'; rows, load = hrpack.container_read(www)
    def get(rel):
        h = hrpack.fnv(rel)
        return load(rows[h]) if h in rows else (www / rel).read_bytes() if (www / rel).exists() else None
    return get, {p.relative_to(www).as_posix() for p in www.rglob('*') if p.is_file()}, r.stdout
px = lambda d: np.asarray(Image.open(io.BytesIO(hrpack.mv_open(d, KEY)[0])).convert('RGBA'))
empty = lambda d: not px(d).any() and px(d).shape == (48, 64, 4)
before = {p: p.read_bytes() for p in src.rglob('*') if p.is_file()}

get, loose, out = copy('all')
assert not (work / 'all/Extras').exists()
for n, d in pictures.items():
    blank = n in ('img/tilesets/Unused', 'img/titles1/Other')
    assert empty(get(n + '.png')) if blank else np.array_equal(px(get(n + '.png')), px(d)), n
assert np.array_equal(px(get('img/pictures/Locked.png_')), px(pictures['img/pictures/Near']))
assert get('img/animations/Fire.png') == pictures['img/animations/Fire'], 'a recoloured picture stays PNG'
assert get('img/pictures/Photo.png') == jpeg.getvalue(), 'a JPEG stays as it is'
assert loose == {'index.html', 'js/rmmz_core.js', 'js/plugins.js', 'data/System.json', 'fonts/f.woff', 'img/titles1/Castle.png', 'movies/intro.webm',
                 'movies/end.webm', 'hardrpg.pak', 'hardrpg.p00', 'hardrpg-packed.json'}, loose
silent, _ = hrpack.mv_open(get('audio/bgm/Song.ogg_'), KEY)
assert hrpack.ogg_info(silent)[2] == 8 and len(silent) < len(bgm) / 3 and hrpack.ogg_info(get('audio/se/Hit.ogg'))[2] == .5
assert len(get('movies/intro.webm')) < 5000 and not get('audio/se/Hit.m4a')
assert re.search(r'left out: PC player', out) and re.search(r'left out: editor files, programs', out) and re.search(r'^all: .* in 11 files', out, re.M), out
report = json.loads(get('hardrpg-packed.json'))
assert set(report['changed']['blank: not named']) == {'img/tilesets/Unused.png', 'img/titles1/Other.png'} and report['maps'] == 'all'

get, loose, out = copy('near', '--maps', 'near:1', '--movies', 'intro*', '--keep-audio', 'bgm/*')
assert empty(get('img/pictures/Far.png')) and not empty(get('img/pictures/Near.png')) and not empty(get('img/pictures/Unnamed.png'))
assert get('data/Map003.json') and json.loads(get('hardrpg-packed.json'))['maps'] == [1, 2]
assert get('movies/intro.webm') == (work / 'm.webm').read_bytes() != get('movies/end.webm') and get('audio/bgm/Song.ogg_') == lock(bgm)

get, loose, out = copy('orig', '--original', 'Near.*,audio/se/*,img/titles1/Other*', '--keep', 'Unused*')
assert (work / 'orig/www/img/pictures/Near.png').read_bytes() == pictures['img/pictures/Near'] and get('audio/se/Hit.ogg') == se
assert {'audio/se/Hit.ogg', 'img/titles1/Other.png'} <= loose and not empty(get('img/tilesets/Unused.png'))

assert 'already exists' in copy('all', ok=False) and 'no such map' in copy('bad', '--maps', '99', ok=False) and not (work / 'bad').exists()
assert before == {p: p.read_bytes() for p in src.rglob('*') if p.is_file()}, 'the game was changed'

# XP/VX/VX Ace: what a script opens itself stays a file (in the container), and no archive appears in a game that had none:
# Pokemon Nova and Desolation read scripts from folders, Xenoverse asks for .png where the file is .PNG, and
# Pokemon Iberia deletes Data/Constants.rxdata when it finds a Game.rgssad.
import zlib
pokemon = work / 'Pokemon'; made = {'Game.ini': b'[Game]\nLibrary=RGSS104E.dll\nScripts=Data\\Scripts.rxdata\n', 'Game.exe': b'MZ', 'RGSS104E.dll': b'MZ',
    'Data/Scripts.rxdata': b'\x04\x08[' + zlib.compress(b"Dir.glob('Data/Scripts/**/*.rb')"), 'Data/Constants.rxdata': b'\x04\x08[', 'Data/!script_order.csv': b'a,b\n',
    'Data/Scripts/001_A/One.rb': b'p 1\n', 'PBS/types.txt': b'[0]\n', 'Audio/SE/Hit.ogg': se, 'Graphics/Pictures/overworldshadow.PNG': jpeg.getvalue()}
for n, d in made.items(): (pokemon / n).parent.mkdir(parents=True, exist_ok=True); (pokemon / n).write_bytes(d)
twin = pokemon / 'Data/constants.rxdata'; twin.write_bytes(b'older'); import os; os.utime(twin, (1e9, 1e9))
(work / 'slim.rb').write_text("require 'fileutils'; FileUtils.cp_r(ARGV[0], ARGV[1])")
for name, more in (('Pokemon small', ()), ('Pokemon loose', ('--loose-files',))):
    subprocess.run([sys.executable, root / 'tools/packer/testcopy.py', pokemon, work / name, '--maps', '1', '--slim-rgss', work / 'slim.rb', *more], check=True, capture_output=True)
    files = {p.relative_to(work / name).as_posix() for p in (work / name).rglob('*') if p.is_file()}
    assert not [f for f in files if '.rgss' in f], files
    assert 'Data/constants.rxdata' not in files
    if more: assert set(made) - {'RGSS104E.dll'} <= files and 'hardrpg.pak' not in files, files
    else: assert 'hardrpg.pak' in files and not files & {'Data/!script_order.csv', 'Data/Scripts/001_A/One.rb', 'Data/Constants.rxdata'}, files
print('testcopy: all checks passed')

# checkcopy.py: a copy with a missing or damaged file is not accepted.
import argparse, checkcopy
a = argparse.Namespace(**{k: '' for k in ('keep_audio', 'movies', 'maps', 'original', 'keep')}, full_size=False, sound='keep', pictures='balanced')
import testcopy as T
p = T.TestPacker(T.TestGame(src, a), a); made = json.loads((work / 'all/www/hardrpg-packed.json').read_text('utf-8'))
changed = [n for v in made['changed'].values() for n in v]
seen = checkcopy.check(p, work / 'all', changed); assert seen['same bytes'] and seen['pictures, packed'], seen
def refused():
    try: checkcopy.check(p, work / 'all', changed)
    except SystemExit as e: return str(e)
system = work / 'all/www/data/System.json'; was = system.read_bytes(); system.write_bytes(was + b' '); assert 'other contents' in refused()
system.unlink(); assert 'missing' in refused(); system.write_bytes(was); assert refused() is None
part = work / 'all/www/hardrpg.p00'; was = part.read_bytes(); part.write_bytes(was[:len(was) // 2]); assert refused()
part.write_bytes(was); print('checkcopy: all checks passed')

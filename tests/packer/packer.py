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

def check_movies(src):
    classifier = H.Packer(H.Game(src), argparse.Namespace(pictures='balanced'))
    for ext in H.VIDEOS:
        assert classifier.convert('Movies/Intro' + ext.upper(), b'movie') == ('video', 'original', b'movie')

for encrypted in (False, True):
    src = work / f'game{encrypted:d}'
    www = mv_game(src, encrypted)
    before = tree(src)
    check_movies(src)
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
                src_f = www / rel
                exp = src_f
                if rel in ('data/Map001.json', 'data/CommonEvents.json'):
                    raw_b = src_f.read_bytes()
                    min_b = H.minify_json(raw_b)
                    assert min_b is not None and json.loads(min_b) == json.loads(raw_b)
                    exp = work / f'exp_{Path(rel).name}'
                    exp.write_bytes(min_b)
                f.write(f'{rel}\t{exp}\t{src_f.stat().st_size}\n')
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
    check_movies(src)
    for mode in H.MODES:
        dst = work / f'rgssout{version}{mode}'
        pack(src, dst, '--pictures', mode)
        raw = (dst / name).read_bytes(); v, new = H.rgss_members(dst / name)
        body = {n: H.rgss_crypt(raw[o:o + s], k) for n, o, s, k in new}
        assert [n[0] for n in new] == [m[0] for m in members] and body[members[4][0]] == members[4][1] and body[members[5][0]] == b'OggSxx'
        assert body[members[2][0]] == members[2][1], 'tilesets stay PNG'
        want = (b'RIFF',) if mode == 'lossless' else (b'HPIC', b'RIFF') if mode == 'same' else (b'HPIC',)
        assert body[members[0][0]][:4] in want and held(dst)['Graphics/Pictures/loose.png'][:4] in want and not (dst / 'Graphics/Pictures').exists()
        assert (dst / 'Game.exe').exists()
        if version == 3: assert new[0][1] == new[3][1], 'equal pictures share one copy'
    assert tree(src) == before

# Sound: OGG (including short bloated SFX), WAV (with 96 kHz downsample & dual-mono folding), and MP3.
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
    # Short bloated 2-second sound effect is now compressed too.
    short_ogg = ogg(work / 'b.ogg', 2)
    short_out = H.audio_convert(short_ogg, 4, True)
    assert short_out and len(short_out) < len(short_ogg) * .8
    # WAV (96 kHz dual-mono) -> 44.1 kHz mono Ogg Vorbis (disk + Vita SE PCM RAM savings).
    t96 = np.arange(96000 * 2) / 96000
    mono96 = (np.sin(t96 * 2 * np.pi * 440) * 12000).astype('<i2')
    st96 = np.stack([mono96, mono96], 1).tobytes()
    wav_hdr = b'RIFF' + struct.pack('<I', 36 + len(st96)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 2, 96000, 96000 * 4, 4, 16) + b'data' + struct.pack('<I', len(st96))
    wav_out = H.audio_convert(wav_hdr + st96, 4, True)
    assert wav_out and wav_out[:4] == b'OggS' and len(wav_out) < len(st96) * .15
    assert H.ogg_info(wav_out)[0] == 44100
    # Above-Nyquist tones must not fold into the audible range at 44.1 kHz.
    for hz in (1000, 30000, 40000):
        tone = (np.sin(t96 * 2 * np.pi * hz) * 16000).astype('<i2')
        encoded = H.audio_convert(wav_hdr + np.stack([tone, tone], 1).tobytes(), 4, True)
        decoded = subprocess.check_output(['ffmpeg', '-v', 'error', '-i', 'pipe:0', '-f', 'f32le', 'pipe:1'], input=encoded)
        samples = np.frombuffer(decoded, dtype='<f4')[4000:48100]
        assert len(samples) == 44100
        if hz == 1000:
            assert np.std(samples) > .25 and np.argmax(abs(np.fft.rfft(samples))) == hz
        else:
            assert np.std(samples) < .001, (hz, np.std(samples))
    # MP3 -> Ogg Vorbis.
    mp3_p = work / 'c.mp3'
    subprocess.run(['ffmpeg', '-v', 'error', '-f', 's16le', '-ar', '44100', '-ac', '2', '-i', '-', '-c:a', 'libmp3lame', '-b:a', '320k', mp3_p],
                   input=pcm[:44100 * 4].tobytes(), check=True)
    mp3_raw = mp3_p.read_bytes()
    mp3_out = H.audio_convert(mp3_raw, 4, False)
    assert mp3_out and mp3_out[:4] == b'OggS' and len(mp3_out) < len(mp3_raw) * .6

# Encrypted MV without readable System.json: skipped without --key, rejected with wrong --key, packed with valid --key.
enc_nokey = work / 'mv_nokey'; k2 = bytes(range(100, 116))
(enc_nokey / 'www/data').mkdir(parents=True); (enc_nokey / 'www/js').mkdir(parents=True); (enc_nokey / 'www/img/pictures').mkdir(parents=True)
(enc_nokey / 'www/index.html').write_bytes(b'<html></html>'); (enc_nokey / 'www/js/rpg_core.js').write_bytes(b'//')
(enc_nokey / 'www/data/System.KEL').write_bytes(b'encrypted-system')
(enc_nokey / 'www/img/pictures/Hero.rpgmvp').write_bytes(H.mv_close(png(photo(640, 480)), H.HEADER, k2))
log_skip = pack(enc_nokey, work / 'mv_nokey_skip', '--pictures', 'balanced')
assert 'encrypted files were skipped' in log_skip
pack(enc_nokey, work / 'mv_nokey_bad', '--pictures', 'balanced', '--key', '00' * 16, ok=False)
pack(enc_nokey, work / 'mv_nokey_ok', '--pictures', 'balanced', '--key', k2.hex())
for name, manual in [('mv_nokey_skip', False), ('mv_nokey_ok', True)]:
    raw = (work / name / 'www/hardrpg-packed.json').read_text()
    assert k2.hex() not in raw
    settings = json.loads(raw)['settings']
    assert settings['manual_key_used'] is manual and settings['preset'] == 'balanced'
rows, load = H.container_read(work / 'mv_nokey_ok/www')
assert H.mv_open(load(rows[H.fnv('img/pictures/Hero.rpgmvp')]), k2)[0][:4] == b'HPIC'

# EasyRPG (2000/2003): WAV -> .ogg, 8-bit indexed BMP -> exact-palette .png, RPG_RT.exe dropped.
er_src = work / 'easy2k'; (er_src / 'Picture').mkdir(parents=True); (er_src / 'Sound').mkdir(parents=True)
(er_src / 'RPG_RT.ldb').write_bytes(b'LcfDataBase'); (er_src / 'RPG_RT.lmt').write_bytes(b'LcfMapTree')
(er_src / 'RPG_RT.exe').write_bytes(b'MZ' + b'\0' * 5000); (er_src / 'Save01.lsd').write_bytes(b'save')
idx_im = Image.fromarray(np.tile(np.arange(64, dtype=np.uint8), (64, 1)), mode='P')
idx_im.putpalette([i % 256 for i in range(768)])
bmp_buf = io.BytesIO(); idx_im.save(bmp_buf, 'BMP'); (er_src / 'Picture/hero.bmp').write_bytes(bmp_buf.getvalue())
t_er = np.arange(44100) / 44100; s_er = (np.sin(t_er * 2 * np.pi * 330) * 15000).astype('<i2').tobytes()
(er_src / 'Sound/hit.wav').write_bytes(b'RIFF' + struct.pack('<I', 36 + len(s_er)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 44100, 88200, 2, 16) + b'data' + struct.pack('<I', len(s_er)) + s_er)
pack(er_src, work / 'easy2k_out', '--pictures', 'balanced')
assert not (work / 'easy2k_out/RPG_RT.exe').exists() and (work / 'easy2k_out/Save01.lsd').exists()
assert (work / 'easy2k_out/Picture/hero.png').exists() and not (work / 'easy2k_out/Picture/hero.bmp').exists()
assert (work / 'easy2k_out/Sound/hit.ogg').read_bytes()[:4] == b'OggS' and not (work / 'easy2k_out/Sound/hit.wav').exists()

import json
packed_files = [f.stat().st_size for f in (work / 'easy2k_out').rglob('*') if f.is_file()]
summary = json.loads((work / 'easy2k_out/hardrpg-packed.json').read_bytes())
assert summary['packer_version'] == H.PACKER_VERSION
assert H.identify(work / 'easy2k_out').endswith('Game Packer v' + H.PACKER_VERSION)
assert summary['files_after'] == len(packed_files) and summary['after'] == sum(packed_files)
assert summary['card_after_64k'] == H.card(packed_files)

# WolfRPG: DXA v8 .wolf repacking & Windows binary stripping.
wf_src = work / 'wolf_game'; wf_src.mkdir()
(wf_src / 'Game.exe').write_bytes(b'MZ' + b'\0' * 5000); (wf_src / 'Game.ini').write_bytes(b'[Game]\n')
wf_items = [(b'BasicData/Game.dat', b'wolfdat' * 20), (b'Picture/bg.png', png(photo(512, 512)))]
H.E.dxa_write(wf_src / 'Data.wolf', wf_items, lambda d: d, no_key=False)
pack(wf_src, work / 'wolf_out', '--pictures', 'balanced')
assert not (work / 'wolf_out/Game.exe').exists()
wf_re = H.E.dxa_open(work / 'wolf_out/Data.wolf')
assert wf_re and len(wf_re['members']) == 2
by_n = {m[1]: H.E.dxa_read_member(work / 'wolf_out/Data.wolf', m[2], m[3], m[4], m[5], m[6], m[7]) for m in wf_re['members']}
assert by_n['BasicData/Game.dat'] == b'wolfdat' * 20 and by_n['Picture/bg.png'][:4] == b'HPIC'

# OpenDT (Dante 98): loose folder strips emulator junk while keeping RPG.EXE, .DAT files and saves loose (0.8.0 compat).
dt_src = work / 'dante_game'; dt_src.mkdir()
for fn in ('PLAYER.DAT', 'MAPCHIP.DAT', 'PALET.DAT', 'RPG.EXE'): (dt_src / fn).write_bytes(fn.encode() * 100)
(dt_src / 'SAVEDATA.001').write_bytes(b'save' * 16)
(dt_src / 'np2.exe').write_bytes(b'emu' * 1000); (dt_src / 'manual.pdf').write_bytes(b'%PDF')
pack(dt_src, work / 'dante_out', '--pictures', 'balanced')
assert not (work / 'dante_out/hardrpg.pak').exists()
assert all((work / 'dante_out' / fn).exists() for fn in ('PLAYER.DAT', 'MAPCHIP.DAT', 'PALET.DAT', 'RPG.EXE', 'SAVEDATA.001'))
assert not (work / 'dante_out/np2.exe').exists() and not (work / 'dante_out/manual.pdf').exists()

# Phase 1 offline optimizations: locality ordering, lexical JSON minification, lossless TrueType font optimization.
sample_paths = ['audio/bgm/Field.ogg', 'img/pictures/cg1.png', 'data/Map010.json', 'data/Map002.json',
                'img/system/Window.png', 'data/Actors.json', 'js/plugins/Foo.js', 'audio/se/Cursor.ogg']
ordered_paths = sorted(sample_paths, key=H.container_sort_key)
assert ordered_paths == ['js/plugins/Foo.js', 'data/Actors.json', 'img/system/Window.png', 'audio/se/Cursor.ogg',
                         'data/Map002.json', 'data/Map010.json', 'img/pictures/cg1.png', 'audio/bgm/Field.ogg'], ordered_paths

raw_json = b'\xef\xbb\xbf{\n  "neg": -0,\n  "dec": 1.00,\n  "text": "keep  spaces\\n\\t\\"quoted\\" \\u3042"\n}\n'
min_json = H.minify_json(raw_json)
assert min_json == b'\xef\xbb\xbf{"neg":-0,"dec":1.00,"text":"keep  spaces\\n\\t\\"quoted\\" \\u3042"}'
assert H.minify_json(min_json) is None
assert H.minify_json(b'{ /* not strict json */ "a": 1 }') is None

# Synthetic valid TrueType font: glyph 0 (.notdef), glyph 1 ('A' with 8 KiB hinting), glyph 2 (unmapped 8 KiB),
# plus DSIG (6 KiB), fpgm (1 KiB), VDMX (1 KiB).
def make_test_ttf():
    g0 = struct.pack('>h4hHH', 1, 0, 0, 10, 10, 0, 0) + b'\x01\x00\x00\x00'
    g1_hint = b'\x00' * 8192
    g1 = struct.pack('>h4hHH', 1, 0, 0, 10, 10, 0, len(g1_hint)) + g1_hint + b'\x01\x00\x00\x00'
    g2 = struct.pack('>h4hHH', 1, 0, 0, 10, 10, 0, 8192) + b'\x00' * 8192 + b'\x01\x00\x00\x00'
    def pad4(b): return b + b'\x00' * ((-len(b)) & 3)
    g0, g1, g2 = pad4(g0), pad4(g1), pad4(g2)
    glyf = g0 + g1 + g2
    loca = struct.pack('>4I', 0, len(g0), len(g0) + len(g1), len(glyf))
    # cmap format 4 mapping U+0041 ('A') -> glyph 1 (delta = 1 - 0x41 = -64 & 0xFFFF)
    sub4 = struct.pack('>7H', 4, 32, 0, 4, 4, 1, 0) + struct.pack('>2HH2H2H2H', 0x41, 0xFFFF, 0, 0x41, 0xFFFF, (1 - 0x41) & 0xFFFF, 1, 0, 0)
    cmap = struct.pack('>HH HHI', 0, 1, 3, 1, 12) + sub4
    head = bytearray(54)
    struct.pack_into('>IH', head, 0, 0x00010000, 0)
    struct.pack_into('>I', head, 12, 0x5F0F3CF5)
    struct.pack_into('>h', head, 50, 1)  # long loca
    hhea = bytearray(36)
    maxp = struct.pack('>IH', 0x00010000, 3) + b'\x00' * 26
    tabs = {b'head': bytes(head), b'hhea': bytes(hhea), b'maxp': maxp, b'cmap': cmap,
            b'loca': loca, b'glyf': glyf, b'fpgm': b'\x01' * 1024, b'VDMX': b'\x02' * 1024, b'DSIG': b'\x03' * 6144}
    tags = sorted(tabs)
    out = bytearray(struct.pack('>I4H', 0x00010000, len(tags), 128, 3, (len(tags) - 8) * 16))
    off = 12 + len(tags) * 16
    bodies = []
    for t in tags:
        b = tabs[t]
        out.extend(struct.pack('>4s3I', t, H._sfnt_checksum(b), off, len(b)))
        pb = pad4(b); bodies.append(pb); off += len(pb)
    for pb in bodies: out.extend(pb)
    return bytes(out)

test_ttf = make_test_ttf()
mv_ttf = H.optimize_font(test_ttf, strip_hinting=True)
rgss_ttf = H.optimize_font(test_ttf, strip_hinting=False)
assert mv_ttf is not None and len(mv_ttf) < len(test_ttf) - 20000
assert rgss_ttf is not None and len(rgss_ttf) < len(test_ttf) - 4096 and len(rgss_ttf) > len(mv_ttf)
# Verify kept tables: MV drops DSIG/fpgm/VDMX, RGSS drops DSIG but keeps fpgm/VDMX
def sfnt_tags(b):
    nt = struct.unpack_from('>H', b, 4)[0]
    return {b[12 + i * 16:16 + i * 16] for i in range(nt)}
assert b'DSIG' not in sfnt_tags(mv_ttf) and b'fpgm' not in sfnt_tags(mv_ttf) and b'VDMX' not in sfnt_tags(mv_ttf)
assert b'DSIG' not in sfnt_tags(rgss_ttf) and b'fpgm' in sfnt_tags(rgss_ttf) and b'VDMX' in sfnt_tags(rgss_ttf)
assert H._sfnt_checksum(mv_ttf) == 0xB1B0AFBA and H._sfnt_checksum(rgss_ttf) == 0xB1B0AFBA

# End-to-end MV pack: System.json stays untouched, Map001.json is minified, font is trimmed, hardrpg.p00 follows locality order.
p1_src = work / 'phase1_mv'
for sub in ('data', 'js/plugins', 'img/system', 'audio/bgm', 'fonts'): (p1_src / sub).mkdir(parents=True)
(p1_src / 'index.html').write_text('<html></html>')
sys_raw = b'{\n  "gameTitle": "Phase1",\n  "advanced": {"screenWidth": 816, "screenHeight": 624}\n}\n'
(p1_src / 'data/System.json').write_bytes(sys_raw)
(p1_src / 'data/Map001.json').write_bytes(b'{\n  "displayName": "Hello  World",\n  "data": [1, 2, 3]\n}\n')
(p1_src / 'js/plugins/Test.js').write_bytes(b'// plugin\n')
(p1_src / 'img/system/Window.png').write_bytes(png(photo(64, 64)))
(p1_src / 'audio/bgm/Theme.ogg').write_bytes(b'OggS' + b'\x00' * 100)
(p1_src / 'fonts/game.ttf').write_bytes(test_ttf)
pack(p1_src, work / 'phase1_mv_out', '--pictures', 'lossless')
assert (work / 'phase1_mv_out/data/System.json').read_bytes() == sys_raw
assert (work / 'phase1_mv_out/fonts/game.ttf').read_bytes() == mv_ttf
p1_rows, p1_load = H.container_read(work / 'phase1_mv_out')
assert p1_load(p1_rows[H.fnv('data/Map001.json')]) == b'{"displayName":"Hello  World","data":[1,2,3]}'
assert p1_rows[H.fnv('js/plugins/Test.js')][0] < p1_rows[H.fnv('img/system/Window.png')][0] < p1_rows[H.fnv('data/Map001.json')][0] < p1_rows[H.fnv('audio/bgm/Theme.ogg')][0]

# Phase 3: RGSS marked GPU blocks (Graphics/Pictures), RGSS Smallest CG downscaling (>960x544),
# and 0.8.0 safety check that MV/MZ .mp3 stays untouched (drmp3 in 0.8.0 expects MP3 bytes, not OggS).
p3_rgss = work / 'phase3_rgss'
for sub in ('Data', 'Graphics/Pictures', 'Graphics/Parallaxes', 'Graphics/Characters'): (p3_rgss / sub).mkdir(parents=True)
(p3_rgss / 'Game.ini').write_bytes(b'[Game]\nLibrary=RGSS301.dll\nTitle=P3RGSS\n')
(p3_rgss / 'Data/System.rvdata2').write_bytes(b'\x04\x080')
y3, x3 = np.mgrid[0:720, 0:1280].astype(float)
painted_hd = np.zeros((720, 1280, 4), np.uint8)
for k in range(3):
    painted_hd[..., k] = np.clip(128 + 90 * np.sin(x3 / (40 + 9 * k)) * np.cos(y3 / (31 + 5 * k)), 0, 255)
painted_hd[..., 3] = 255
(p3_rgss / 'Graphics/Pictures/cg_hd.png').write_bytes(png(painted_hd))
(p3_rgss / 'Graphics/Parallaxes/bg.png').write_bytes(png(photo(800, 600)))
(p3_rgss / 'Graphics/Characters/hero.png').write_bytes(png(photo(576, 384, holes=True)))
pack(p3_rgss, work / 'phase3_rgss_bal', '--pictures', 'balanced')
p3_rows_b, p3_load_b = H.container_read(work / 'phase3_rgss_bal')
cg_b = p3_load_b(p3_rows_b[H.fnv('Graphics/Pictures/cg_hd.png')])
bg_b = p3_load_b(p3_rows_b[H.fnv('Graphics/Parallaxes/bg.png')])
assert cg_b[:4] == b'HPIC' and cg_b[5] == 4 and (cg_b[6] & 1) == 1  # marked opaque BC1 GPU blocks
assert (bg_b[6] & 1) == 0 if bg_b[:4] == b'HPIC' else True         # parallax NOT marked (Plane GL_REPEAT safety)
pack(p3_rgss, work / 'phase3_rgss_small', '--pictures', 'small')
p3_rows_s, p3_load_s = H.container_read(work / 'phase3_rgss_small')
cg_s = p3_load_s(p3_rows_s[H.fnv('Graphics/Pictures/cg_hd.png')])
assert cg_s[:4] == b'HPIC' and struct.unpack_from('<4I', cg_s, 8) == (1280, 720, 960, 540)

if shutil.which('ffmpeg'):
    p3_mv = work / 'phase3_mv'
    for sub in ('data', 'js', 'audio/bgm'): (p3_mv / sub).mkdir(parents=True)
    (p3_mv / 'index.html').write_text('<html></html>')
    (p3_mv / 'data/System.json').write_bytes(b'{"gameTitle":"P3MV"}')
    subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y', '-f', 'lavfi', '-i', 'sine=f=440:r=44100:d=3',
                    '-c:a', 'libmp3lame', '-b:a', '320k', str(p3_mv / 'audio/bgm/Field.mp3')], check=True)
    orig_mp3 = (p3_mv / 'audio/bgm/Field.mp3').read_bytes()
    pack(p3_mv, work / 'phase3_mv_out', '--pictures', 'balanced')
    mv3_rows, mv3_load = H.container_read(work / 'phase3_mv_out')
    mp3_packed = mv3_load(mv3_rows[H.fnv('audio/bgm/Field.mp3')])
    assert mp3_packed == orig_mp3, '0.8.0 compat: MV/MZ .mp3 must remain original MP3 bytes'

# Phase 4: MV map manifest + BFS co-access locality ordering inside hardrpg.pak.
p4_mv = work / 'phase4_mv'
for sub in ('data', 'js', 'img/tilesets', 'img/characters', 'img/pictures', 'audio/bgm'):
    (p4_mv / sub).mkdir(parents=True)
(p4_mv / 'index.html').write_text('<html></html>')
(p4_mv / 'data/System.json').write_text(json.dumps({'gameTitle': 'P4MV', 'startMapId': 1}))
(p4_mv / 'data/Tilesets.json').write_text(json.dumps([None, {'id': 1, 'tilesetNames': ['Town_A1']}]))
(p4_mv / 'data/Map001.json').write_text(json.dumps({
    'tilesetId': 1, 'autoplayBgm': True, 'bgm': {'name': 'Town'},
    'events': [None, {'pages': [{'image': {'characterName': 'Hero'},
        'list': [{'code': 201, 'parameters': [0, 2, 1, 1, 0, 0]},
                 {'code': 231, 'parameters': [1, 'IntroCG']}]}]}]
}))
(p4_mv / 'data/Map002.json').write_text(json.dumps({
    'tilesetId': 1, 'events': [None, {'pages': [{'image': {'characterName': 'Boss'}, 'list': []}]}]
}))
for rel in ('img/tilesets/Town_A1.png', 'img/characters/Hero.png', 'img/characters/Boss.png', 'img/pictures/IntroCG.png'):
    (p4_mv / rel).write_bytes(png(photo(64, 64)))
(p4_mv / 'audio/bgm/Town.ogg').write_bytes(b'OggS' + b'\0' * 128)
pack(p4_mv, work / 'phase4_mv_out', '--pictures', 'lossless', '--sound', 'keep')
p4_rows, p4_load = H.container_read(work / 'phase4_mv_out')
assert H.fnv('hardrpg-manifest.json') in p4_rows
p4_manifest = json.loads(p4_load(p4_rows[H.fnv('hardrpg-manifest.json')]).decode('utf-8'))
assert p4_manifest['v'] == 1 and '1' in p4_manifest['maps'] and '2' in p4_manifest['maps']
assert 'img/characters/Hero.png' in p4_manifest['maps']['1']['img']
assert 'img/pictures/IntroCG.png' in p4_manifest['maps']['1']['img']
assert 2 in p4_manifest['maps']['1']['next']
assert p4_rows[H.fnv('img/characters/Hero.png')][0] < p4_rows[H.fnv('img/characters/Boss.png')][0]
p4_rep = json.loads((work / 'phase4_mv_out/hardrpg-packed.json').read_bytes())
assert p4_rep['manifest_maps'] == 2 and p4_rep['container_order'] == 'map-bfs'

print('game packer: all checks passed')

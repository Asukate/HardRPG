#!/usr/bin/env python3
"""A small, packed copy of a game for ONE test on a Vita. For tests on your own console only: never pass it on.

  testcopy.py GAME_FOLDER NEW_FOLDER [--keep-audio GLOBS] [--movies GLOBS] [--maps 3,7 | near:4]
              [--original GLOBS] [--keep GLOBS] [--pictures lossless|balanced|small]

GAME_FOLDER is only read. MV/MZ:
  - sounds become silence of about the same length, movies a short black clip; --keep-audio 'bgm/*' and
    --movies 'intro*' keep the ones named
  - pictures of the engine's own folders that no data file, script or plugin names become transparent, at their size
  - with --maps also those only other maps name; near:4 is every map at most 4 doors from the start
  - the PC player, editor files and second copies of sounds are left out
  - everything small then goes into hardrpg.pak; pictures keep their size and fine detail (--pictures lossless: every pixel)
XP/VX/VX Ace goes through slim-game.rb first (needs --maps with numbers). Loose files go into hardrpg.pak, never into an
archive: Ruby's File and Dir do not see what is in one, and Pokemon Essentials deletes data files when it finds one.
--loose-files leaves them loose, for HardRPG without the reader for all files.

--original keeps files byte for byte and outside the container (for a report about that picture, sound or movie);
--keep keeps files that would become blank or silent. GLOBS: 'img/pictures/Smoke*,audio/bgm/*'; a name without a
folder matches anywhere. What was changed is printed, and listed in hardrpg-packed.json in the copy.
At the end every file is read back out of the copy (checkcopy.py).

Reading an MV/MZ copy needs HardRPG with the packed game reader."""
import argparse, collections, fnmatch, functools, io, json, os, re, shutil, struct, subprocess, sys, tempfile
from pathlib import Path
import checkcopy
import hrpack
from hrpack import Game, Packer, mv_open, mv_close, mb

SOUND = {'.ogg', '.ogg_', '.rpgmvo', '.m4a', '.m4a_', '.rpgmvm', '.mp3', '.wav'}
MOVIE = {'.webm': ['-c:v', 'libvpx', '-b:v', '8k'], '.mp4': ['-c:v', 'libx264', '-pix_fmt', 'yuv420p']}
EDITOR = {'.psd', '.xcf', '.kra', '.clip', '.sai', '.sai2', '.ase', '.aseprite', '.rmmzproject', '.rpgproject', '.rar', '.zip', '.7z', '.blend', '.exe', '.dll', '.msi'}
# Their names come from the data files; img/pictures and plugin folders are often named by scripts, so they stay.
NAMED = {'animations', 'battlebacks1', 'battlebacks2', 'characters', 'enemies', 'faces', 'parallaxes', 'sv_actors', 'sv_enemies',
         'tilesets', 'titles1', 'titles2'}
STREAMED = 1536 << 10     # sounds up to this are read whole by the runtime, and may be in the container
LARGE = 4 << 20           # pixels: PNG is decoded in strips, WebP needs all of it in memory


def globs(text):
    return [g.strip().lower() for g in (text or '').split(',') if g.strip()]


def match(rel, patterns):
    rel = rel.lower()
    return any(fnmatch.fnmatchcase(rel, g) or fnmatch.fnmatchcase(rel, '*/' + g) or
               fnmatch.fnmatchcase(rel.rsplit('.', 1)[0], '*/' + g) for g in patterns)


def ffmpeg(*args):
    subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', *map(str, args)], check=True)


@functools.lru_cache(None)
def silence(kind, seconds):
    with tempfile.TemporaryDirectory(prefix='testcopy-') as t:
        out = Path(t, 'a.' + kind)
        codec = {'ogg': ['-c:a', 'libvorbis', '-q:a', '0'], 'm4a': ['-c:a', 'aac', '-b:a', '32k'], 'mp3': ['-b:a', '32k'], 'wav': []}[kind]
        ffmpeg('-f', 'lavfi', '-i', 'anullsrc=r=44100:cl=stereo', '-t', seconds, *codec, out)
        return out.read_bytes()


@functools.lru_cache(None)
def black(ext):
    with tempfile.TemporaryDirectory(prefix='testcopy-') as t:
        ffmpeg('-f', 'lavfi', '-i', 'color=c=black:s=64x64:r=10:d=0.4', *MOVIE[ext], Path(t, 'a' + ext))
        return Path(t, 'a' + ext).read_bytes()


def seconds_of(data):
    info = hrpack.ogg_info(data)
    if not info:
        with tempfile.NamedTemporaryFile(prefix='testcopy-') as f:
            f.write(data); f.flush()
            r = subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', f.name], capture_output=True, text=True)
        try:
            return float(r.stdout)
        except ValueError:
            return 1
    return info[2]


def walk(node):
    """Every dict of a data file."""
    if isinstance(node, dict):
        yield node
        node = node.values()
    elif not isinstance(node, list):
        return
    for x in node:
        yield from walk(x)


class TestGame(Game):
    def __init__(self, root, a):
        super().__init__(root)
        self.a, self.loose_reason = a, {}
        self.keep, self.original = globs(a.keep), globs(a.original)
        self.audio, self.movies = globs(a.keep_audio), globs(a.movies)
        data = {f.name: json.loads(f.read_text('utf-8-sig', 'replace')) for f in sorted((self.www / 'data').glob('*.json')) if f.stat().st_size}
        maps = {int(n[3:-5]): d for n, d in data.items() if re.fullmatch(r'Map\d+\.json', n)}
        system = data['System.json']
        self.titles = {str(system.get(k, '')).lower() for k in ('title1Name', 'title2Name')}
        if a.maps and a.maps.startswith('near:'):
            here = {system['startMapId']}
            for _ in range(int(a.maps[5:])):
                here |= {c['parameters'][1] for m in here if m in maps for c in walk(maps[m])
                         if c.get('code') == 201 and c['parameters'][0] == 0 and c['parameters'][1] in maps}
            self.maps = here
        else:
            self.maps = {int(m) for m in a.maps.split(',')} if a.maps else set(maps)
        if self.maps - set(maps):
            sys.exit(f'no such map: {sorted(self.maps - set(maps))}')
        self.all_maps = len(maps)
        # Every word the kept part of the game holds: file names are whole strings, or part of one in scripts.
        words, scripts, self.elsewhere = set(), [], set()
        tilesets = {maps[m].get('tilesetId') for m in self.maps}
        tilesets |= {c['parameters'][0] for n, d in data.items() if n not in {f'Map{m:03}.json' for m in maps if m not in self.maps}
                     for c in walk(d) if c.get('code') == 282 and c.get('parameters')}
        def add(node):
            if isinstance(node, str):
                words.add(node.lower()) if len(node) < 80 else scripts.append(node.lower())
                if len(node) < 80: words.update(re.split(r'[/\\]', node.lower()))
                if any(c in node for c in '"\'<:') : scripts.append(node.lower())
            elif isinstance(node, (dict, list)):
                for x in node.values() if isinstance(node, dict) else node:
                    add(x)
        for n, d in data.items():
            if re.fullmatch(r'Map\d+\.json', n) and int(n[3:-5]) not in self.maps:
                for x in walk(d):
                    self.elsewhere |= {v.lower() for y in x.values() for v in (y if isinstance(y, list) else [y]) if isinstance(v, str)}
                continue
            if n == 'Tilesets.json':
                d = [t for i, t in enumerate(d) if i in tilesets]
            add(d)
        for f in [self.www / 'js/plugins.js', *(self.www / 'js/plugins').rglob('*.js')]:
            scripts.append(f.read_text('utf-8-sig', 'replace').lower())
        self.words, self.scripts = words, '\n'.join(scripts)
        # Recoloured pictures stay PNG: only for PNG does the runtime do that while decoding.
        self.hue = {str(d[k]).lower() for d in walk([data.get('Animations.json'), data.get('Enemies.json')])
                    for k, h in (('animation1Name', 'animation1Hue'), ('animation2Name', 'animation2Hue'), ('battlerName', 'battlerHue')) if d.get(h)}

    def local(self, rel):
        return rel[len(self.prefix):] if rel.startswith(self.prefix) else rel

    def rule(self, rel):
        """'original', 'silent', 'black', 'blank' or 'pack'."""
        p = self.local(rel)
        parts, ext = p.lower().split('/'), Path(p).suffix.lower()
        stem = Path(p).name.split('.')[0].lower()
        if match(p, self.original):
            return 'original'
        if match(p, self.keep):
            return 'pack'
        if parts[0] == 'audio' and ext in SOUND:
            return 'pack' if match(p, self.audio) else 'silent'
        if parts[0] in ('movies', 'videos') and ext in MOVIE:
            return 'pack' if match(p, self.movies) else 'black'
        if parts[0] == 'img' and len(parts) > 2 and ext in hrpack.PICTURES and \
                (parts[1] in NAMED or stem in self.elsewhere) and not self.named(stem):
            return 'blank'
        return 'pack'

    @functools.lru_cache(None)
    def named(self, stem):
        short = re.sub(r'[\W_]*\d+$', '', stem)     # a script may add the number: 'door_' + n
        return stem in self.words or stem in self.scripts or \
            (short != stem and len(short) > 2 and re.search('[\'"`/]' + re.escape(short) + r'[\W_]*[\'"`]', self.scripts) is not None)

    def dropped(self, rel, have):
        why = super().dropped(rel, have)
        if why or match(self.local(rel), self.original):
            return why
        if not rel.startswith(self.prefix):
            return 'beside www'      # soundtracks, manuals: HardRPG reads nothing there
        p = self.local(rel).lower()
        return 'editor files, programs' if Path(p).suffix in EDITOR or p.endswith('.js.map') or re.fullmatch(r'img/tilesets/.*\.txt', p) else None

    few_files = False       # these copies also run on builds that cannot read all of a game from its container

    def in_container(self, rel):
        if not rel.startswith(self.prefix):
            return False
        p = self.local(rel).lower()
        parts, ext, stem = p.split('/'), Path(p).suffix, Path(p).name.split('.')[0]
        if match(p, self.original):
            return False
        if super().in_container(rel) or parts[0] == 'effects' and len(parts) > 1 or p.startswith('js/plugins/') and ext == '.js':
            return True
        if p.startswith(('img/titles1/', 'img/titles2/')) and ext in hrpack.PICTURES:
            return stem not in self.titles                       # the launcher shows those two
        return parts[0] == 'audio' and rel in self.short_sounds  # noted while converting


class TestPacker(Packer):
    def __init__(self, game, args):
        super().__init__(game, args)
        self.changed = collections.defaultdict(list)
        game.short_sounds = set()

    def variant(self, rel):
        g = self.g
        stem = Path(rel).name.split('.')[0].lower()
        return g.rule(rel) + ('|hue' if stem in g.hue else '')

    def convert(self, rel, data):
        g, rule = self.g, self.g.rule(rel)
        kind = 'sound' if rule == 'silent' else 'video' if rule == 'black' else 'picture'
        if rule == 'original':
            return ('picture' if Path(rel).suffix.lower() in hrpack.PICTURES else 'other'), 'original, as asked', data
        plain, header = mv_open(data, g.key)
        if rule == 'silent':
            ext = Path(rel).suffix.lower()
            form = 'ogg' if plain[:4] == b'OggS' else 'wav' if plain[:4] == b'RIFF' else 'm4a' if ext in ('.m4a', '.m4a_', '.rpgmvm') else 'mp3'
            t, n = seconds_of(plain), .25
            while n * 1.4 < t and n < 64:
                n *= 2
            return kind, 'silence', mv_close(silence(form, n), header, g.key)
        if rule == 'black':
            return kind, 'black clip', black(Path(rel).suffix.lower())
        if rule == 'blank' or Path(rel).suffix.lower() in hrpack.PICTURES:
            from PIL import Image
            Image.MAX_IMAGE_PIXELS = None
            try:
                size = Image.open(io.BytesIO(plain)).size
            except OSError:
                return kind, 'original', data
            if rule == 'blank':
                b = io.BytesIO()
                Image.new('RGBA', size).save(b, 'PNG', optimize=True)
                return kind, 'blank: not named', mv_close(b.getvalue(), header, g.key)
            if self.variant(rel).endswith('hue'):
                return kind, 'original: recoloured', data
            if plain[:2] == b'\xff\xd8' and self.a.pictures == 'lossless':
                return kind, 'original: JPEG', data       # decoders round differently
            if size[0] * size[1] > LARGE and self.a.pictures == 'lossless':
                return kind, 'original: very large', data
        return super().convert(rel, data)

    def finished(self, f, r):
        """Called for every file with its result, also after an interruption."""
        rel = f[0]
        if self.g.local(rel).lower().startswith('audio/') and r['size'] <= STREAMED and \
                Path(rel).suffix.lower() in ('.ogg', '.ogg_', '.rpgmvo', '.wav'):
            self.g.short_sounds.add(rel)
        if r['how'] in ('silence', 'black clip', 'blank: not named'):
            self.changed[r['how']].append(self.g.local(rel))

    def report(self):
        g = self.g
        return {'test_copy': 'for one test on your own console, not for passing on',
                'maps': 'all' if not g.a.maps else sorted(g.maps), 'maps_in_game': g.all_maps, 'changed': dict(self.changed)}


def checked(p, a):
    changed = [n for v in getattr(p, 'changed', {}).values() for n in v]
    print('  read back: ' + ', '.join(f'{n} {k}' for k, n in checkcopy.check(p, a.out, changed, a.reader).items()))


def pack_rgss(a):
    """slim-game.rb, then the packer."""
    tool = Path(a.slim_rgss)
    if not a.maps or not re.fullmatch(r'[\d,]+', a.maps):
        sys.exit('XP, VX and VX Ace games need --maps with the numbers of the tested maps')
    if a.original or a.keep:
        sys.exit('--original and --keep only work for MV and MZ')
    with tempfile.TemporaryDirectory(prefix='.testcopy-', dir=a.out.parent) as t:
        slim = Path(t, a.game.name)
        subprocess.run(['ruby', tool, a.game, slim, '--maps', a.maps, *(['--real-audio', a.keep_audio] if a.keep_audio else ['--real-audio', 'none'])], check=True)
        g = Game(slim)
        for p in slim.rglob('*'):       # the packer looks at dates where two names differ only in capitals
            if (a.game / p.relative_to(slim)).is_file():
                shutil.copystat(a.game / p.relative_to(slim), p)
        for p in [*g.home.rglob('*.[dD][lL][lL]')]:
            p.unlink()   # RGSS's own and add-ons: Windows code
        g = Game(slim)
        g.few_files = not a.loose_files
        p = Packer(g, a)
        hrpack.pack(p, a.out)
        checked(p, a)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('game', type=Path)
    ap.add_argument('out', type=Path)
    for o in ('--keep-audio', '--movies', '--maps', '--original', '--keep'):
        ap.add_argument(o, default='')
    ap.add_argument('--pictures', choices=hrpack.MODES, default='balanced')
    ap.add_argument('--loose-files', action='store_true', help='XP/VX/VX Ace: no container')
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--slim-rgss', default=os.environ.get('SLIM_GAME_RB', 'slim-game.rb'), help='path of slim-game.rb')
    ap.add_argument('--reader', default=os.environ.get('HRPACK_READER'), help="tests/packer/reader.cpp built for the PC, to read the copy through the runtime's file layer too")
    a = ap.parse_args()
    a.game, a.out, a.sound, a.full_size = a.game.absolute(), a.out.absolute(), 'keep', a.pictures == 'lossless'
    if not a.game.is_dir():
        sys.exit(f'{a.game} is not a folder')
    if a.out.exists():
        sys.exit(f'{a.out} already exists: choose a new folder')
    g = Game(a.game)
    if not g.www:
        return pack_rgss(a)
    g = TestGame(a.game, a)
    p = TestPacker(g, a)
    hrpack.pack(p, a.out)
    checked(p, a)
    for how, files in p.changed.items():
        print(f'  {how}: {len(files)} files, e.g. {", ".join(files[:4])}')
    kept = {}
    for d, _, names in os.walk(a.out):
        for n in names:
            kept[Path(d, n).relative_to(a.out).as_posix()] = Path(d, n).stat().st_size
    print(f'\n{a.out.name}: {mb(sum(kept.values()))} in {len(kept)} files; largest: ' +
          ', '.join(f'{n} {mb(s)}' for n, s in sorted(kept.items(), key=lambda x: -x[1])[:5]))


if __name__ == '__main__':
    main()

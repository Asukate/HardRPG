#!/usr/bin/env python3
"""hrpack.py --many: every game of a folder, with what cannot be packed named. many.py WORK_FOLDER (games made by demo.py in it)"""
import hashlib, subprocess, sys
from pathlib import Path
work = Path(sys.argv[1]); games, out = work / 'games', work / 'many'
tool = Path(__file__).resolve().parents[2] / 'tools/packer/hrpack.py'
sys.path.insert(0, str(tool.parent)); import hrpack
tree = lambda d: {p.relative_to(d): hashlib.sha256(p.read_bytes()).digest() for p in d.rglob('*') if p.is_file()}
run = lambda *a: subprocess.run([sys.executable, tool, '--many', out, games, '--pictures', 'lossless', *a], capture_output=True, text=True)
before = tree(games)
r = run()
assert r.returncode == 1 and '7 games found, 5 folders left out' in r.stdout, r.stdout + r.stderr
for t in ('Half Moon: not complete: the data folder is missing', 'Tin Soldier: not complete: RPG_RT.lmt is missing', 'Glass Wing: not possible: its files are inside resources/app.asar', 'Holiday photos: no supported RPG game', 'failed   Broken Compass: Game.rgssad: '):
    assert t in r.stdout, t
want = ['Lantern Keeper', 'Night Ferry', 'Paper Lanterns', 'Paper Lanterns 2', 'Snow Line', 'Tide Clock']
assert sorted(p.name for p in out.iterdir()) == want
one = tree(out)
paper = 'Snow Line/Graphics/System/Paper.png'
rows, load = hrpack.container_read(out / 'Snow Line')
assert load(rows[hrpack.fnv(paper.split('/', 1)[1])]) == (games / 'Library/VX' / paper).read_bytes(), 'a JPEG was changed without loss'
r = run()
assert r.stdout.count('a packed copy is already there') == 12 and tree(out) == one     # once while working, once in the list
(out / 'Snow Line/hardrpg-packed.json').unlink()
r = run('--replace')
assert 'skipped  Snow Line: a folder with this name is there, and is not a packed copy' in r.stdout and r.stdout.count('\ndone ') == 5, r.stdout
assert sorted(p.name for p in out.iterdir()) == want
r = subprocess.run([sys.executable, tool, '--many', games / 'Paper Lanterns/new', games], capture_output=True, text=True)
assert 'is inside the game' in r.stderr
assert tree(games) == before, 'an original changed'
print('many games: all checks passed')

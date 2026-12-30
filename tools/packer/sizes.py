#!/usr/bin/env python3
"""Notes the sizes from before the packing in a copy made without them: sizes.py COPY NEW_COPY GAME_FOLDER

A game may compare the sizes of its files and stop when one changed (hpak.h). GAME_FOLDER is what COPY was made from; it and
COPY are only read. Nothing is converted again. Files that are not in GAME_FOLDER keep the size they have, and are named."""
import json, shutil, sys
from pathlib import Path
from hrpack import Game, container_names, container_read, container_sizes, container_sizes_read, fnv


def sizes(old, new, source):
    if new.exists() or old in new.parents:
        sys.exit(f'{new}: choose a new folder outside {old}')
    homes = [p.parent for p in sorted(old.rglob('hardrpg.pak'))]
    if len(homes) != 1:
        sys.exit(f'{old} has no container')
    home_old = homes[0]
    prefix = home_old.relative_to(old)
    first = source / prefix if (source / prefix / 'js').is_dir() else Game(source).home
    was = {}
    for p in first.rglob('*'):
        if p.is_file():
            low = p.relative_to(first).as_posix().lower()     # of two names in other capitals, the newest was packed
            when = p.stat()
            if low not in was or when.st_mtime_ns > was[low][1]:
                was[low] = when.st_size, when.st_mtime_ns
    names = container_names(home_old)
    rows, _ = container_read(home_old)
    own = lambda p: p.parent == home_old and p.name.startswith('hardrpg')
    near = {p.relative_to(home_old).as_posix(): p.stat().st_size for p in home_old.rglob('*') if p.is_file() and not own(p)}
    unknown = [n for n in [*names, *near] if n.lower() not in was]
    work = new.with_name(new.name + '.packing')
    if work.exists():
        sys.exit(f'{work} is in the way')
    shutil.copytree(old, work, symlinks=True)
    home = work / prefix
    original = {n: was[n.lower()][0] for n in names if n.lower() in was}
    loose = {n: (now, was[n.lower()][0]) for n, now in near.items() if n.lower() in was}
    container_sizes(home, original, loose)

    # Read back: the sizes, and everything that was there before.
    inside, beside = container_sizes_read(home)
    bad = [n for n in names if inside[fnv(n)] != original.get(n, rows[fnv(n)][2])]
    bad += [n for n, (now, before) in loose.items() if now != before and beside.get(fnv(n)) != (now, before)]
    changed = {'hardrpg.pak', *(p.name for p in home_old.glob('hardrpg.p[0-9][0-9]'))}
    for p in old.rglob('*'):
        if p.is_file():
            a, b = p, work / p.relative_to(old)
            with a.open('rb') as x, b.open('rb') as y:
                at = 0
                while piece := x.read(1 << 22):
                    other = y.read(len(piece))
                    if p.parent == home_old and p.name == 'hardrpg.pak' and at == 0:
                        piece, other = piece[:20] + piece[24:], other[:20] + other[24:]
                    if piece != other:
                        bad.append(p.name)
                        break
                    at += len(piece)
                if not (p.parent == home_old and p.name in changed) and y.read(1):
                    bad.append(p.name)
    if bad:
        sys.exit(f'{len(bad)} files did not come out right: {bad[:5]}')
    report = json.loads((home / 'hardrpg-packed.json').read_text('utf-8'))
    report['after'] = sum(p.stat().st_size for p in work.rglob('*') if p.is_file())
    (home / 'hardrpg-packed.json').write_text(json.dumps(report, indent=1, ensure_ascii=False), 'utf-8', 'replace')
    work.rename(new)
    print(f'{old.name}: {sum(original[n] != rows[fnv(n)][2] for n in original)} of {len(names)} packed files and '
          f'{len(beside)} of {len(near)} files next to them had another size; {len(unknown)} not in the game folder' + (f': {unknown[:6]}' if unknown else ''), flush=True)


if __name__ == '__main__':
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    sizes(*(Path(p).absolute() for p in sys.argv[1:]))

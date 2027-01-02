#!/usr/bin/env python3
"""Turns a packed copy into one with far fewer files: bundle.py COPY NEW_COPY

A copy made before the container held sounds, scripts and the files of XP, VX and VX Ace games gets the same container
hrpack.py writes now. Nothing is converted again; every file is read back and compared. COPY is not changed.
Sizes from before the packing are kept if COPY has them; else sizes.py adds them."""
import hashlib, json, shutil, sys
from pathlib import Path
import hrpack
from hrpack import Game, container_names, container_read, container_sizes, container_sizes_read, container_sort_key, container_write, fnv, mb


def bundle(old, new):
    if new.exists() or old in new.parents:
        sys.exit(f'{new}: choose a new folder outside {old}')
    g = Game(old)
    if not (g.home / 'hardrpg-packed.json').is_file():
        sys.exit(f'{old} is not a packed copy')
    report = json.loads((g.home / 'hardrpg-packed.json').read_text('utf-8'))
    inside, loose, dropped, load, known = {}, [], [], None, None
    if (g.home / 'hardrpg.pak').exists():
        rows, load = container_read(g.home)
        inside = {n: rows[fnv(n)] for n in container_names(g.home)}
        known = container_sizes_read(g.home)
    files = sorted(p.relative_to(old).as_posix() for p in old.rglob('*') if p.is_file())
    have = {f.lower() for f in files}
    for f in files:
        local = f[len(g.prefix):] if f.startswith(g.prefix) else None
        if local and '/' not in local and local.startswith('hardrpg') and (local == 'hardrpg-packed.json' or local[:9] in ('hardrpg.p',)):
            continue
        if g.dropped(f, have) == 'second copy beside www':
            dropped.append(f)
        elif g.in_container(f):
            if local in inside:
                sys.exit(f'{f} is there twice, also in the container')
            inside[local] = None
        else:
            loose.append(f)
    # A file left out because of its twin: the twin may lie in the old container.
    if g.www and g.prefix:
        top = Path(g.prefix[:-1]).parent
        for f in loose[:]:
            try:
                twin = inside.get(Path(f).relative_to(top).as_posix()) if not f.startswith(g.prefix) else None
            except ValueError:
                continue
            if twin and twin[2] == (old / f).stat().st_size and load(twin) == (old / f).read_bytes():
                loose.remove(f)
                dropped.append(f)
    read = lambda n: load(inside[n]) if inside[n] else (g.home / n).read_bytes()
    work = new.with_name(new.name + '.packing')
    if work.exists():
        sys.exit(f'{work} is in the way')
    home = work / g.prefix
    home.mkdir(parents=True)
    sums = {}
    def noted(n):
        data = read(n)
        sums[n] = hashlib.sha256(data).digest()
        return data
    if inside:
        container_write(home, sorted(inside, key=container_sort_key), noted, g.raw_in_container)
    for f in loose:
        (work / f).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(old / f, work / f)
    if inside:
        rows, load_new = container_read(home)
        bad = [n for n in inside if hashlib.sha256(load_new(rows[fnv(n)])).digest() != sums[n]]
        if bad or sorted(container_names(home)) != sorted(inside):
            sys.exit(f'{len(bad)} files did not come out right: {bad[:5]}')
    if known:
        def was(n):
            size = (g.home / n).stat().st_size if (g.home / n).is_file() else None
            return known[0][fnv(n)] if size is None else known[1].get(fnv(n), (size, size))[1]
        beside = [f[len(g.prefix):] for f in loose if f.startswith(g.prefix)]
        container_sizes(home, {n: was(n) for n in inside}, {n: ((g.home / n).stat().st_size, was(n)) for n in beside})
    for f in loose:
        with (old / f).open('rb') as a, (work / f).open('rb') as b:
            if hashlib.file_digest(a, 'sha256').digest() != hashlib.file_digest(b, 'sha256').digest():
                sys.exit(f'{f} did not come out right')
    for f in dropped:
        report['left_out']['second copy beside www'] = report['left_out'].get('second copy beside www', 0) + (old / f).stat().st_size
    report['left_out_files'] += dropped
    sizes = [p.stat().st_size for p in work.rglob('*') if p.is_file()]
    report.update(after=sum(sizes), files_after=len(sizes), card_after_64k=hrpack.card(sizes))
    (home / 'hardrpg-packed.json').write_text(json.dumps(report, indent=1, ensure_ascii=False), 'utf-8', 'replace')
    work.rename(new)
    before = [(old / f).stat().st_size for f in files]
    print(f'{old.name}: {len(files)} -> {len(sizes) + 1} files, {mb(sum(before))} -> {mb(sum(sizes))}'
          f' ({mb(hrpack.card(before))} -> {mb(hrpack.card(sizes))} on the card); {len(inside)} in the container, {len(dropped)} left out')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    bundle(Path(sys.argv[1]).absolute(), Path(sys.argv[2]).absolute())

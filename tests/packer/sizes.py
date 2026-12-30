#!/usr/bin/env python3
"""The sizes files had before the packing (hpak.h): both writers, a copy that gets them later, and the edges of a volume. Needs zstandard and node."""
import json, subprocess, sys, tempfile
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / 'tools/packer'))
import hrpack
from hrpack import container_names, container_read, container_sizes, container_sizes_read, container_write, fnv

files = {'data/a.json': b'a' * 5000, 'img/b.png': b'b' * 77, 'img/c.png': b'b' * 77, 'img/Sub/d.png': b'', 'x/y.txt': b'y' * 40}
before = {'data/a.json': 5000, 'img/b.png': 12558, 'img/c.png': 11501, 'img/Sub/d.png': 9}      # y.txt: not known
loose = {'title.png': (10, 20), 'Game.rgss3a': (30, 99), 'same.txt': (5, 5)}
want = {**{fnv(n): s for n, s in before.items()}, fnv('x/y.txt'): 40}, {fnv(n): loose[n] for n in ('title.png', 'Game.rgss3a')}

with tempfile.TemporaryDirectory() as t:
    t = Path(t)
    for volume in (1 << 31, 256, 192, 176):        # small volumes: the table lies in one of its own
        hrpack.VOLUME = volume
        d = t / str(volume)
        d.mkdir()
        try:
            container_write(d, sorted(files), files.get)
        except ValueError:
            assert volume < 200
            continue
        assert container_sizes_read(d) is None
        container_sizes(d, before, loose)
        assert container_sizes_read(d) == want, volume
        rows, load = container_read(d)
        assert sorted(container_names(d)) == sorted(files) and all(load(rows[fnv(n)]) == b for n, b in files.items())
        try:
            container_sizes(d, before, loose)
            assert False, 'noted twice'
        except ValueError:
            pass
    hrpack.VOLUME = 1 << 31
    web = t / 'web'
    web.mkdir()
    script = f'''
import {{ ContainerWriter }} from {json.dumps((ROOT / 'tools/packer/web/formats.js').as_uri())};
import fs from 'node:fs';
const c = new ContainerWriter(async n => {{ const f = fs.openSync({json.dumps(str(web))} + '/' + n, 'w'); return {{ write: async d => fs.writeSync(f, d), close: async () => fs.closeSync(f) }}; }});
for (const [n, b, s] of {json.dumps([[n, list(b), before.get(n, len(b))] for n, b in sorted(files.items())])}) await c.add(n, b.join(), new Uint8Array(b), b.length, s);
fs.writeFileSync({json.dumps(str(web))} + '/hardrpg.pak', await c.finish({json.dumps([[n, *s] for n, s in loose.items()])}));
'''
    (t / 'w.mjs').write_text(script)
    subprocess.run(['node', t / 'w.mjs'], check=True)
    assert container_sizes_read(web) == want
    rows, load = container_read(web)
    assert sorted(container_names(web)) == sorted(files) and all(load(rows[fnv(n)]) == b for n, b in files.items())
print('PASS sizes from before the packing')

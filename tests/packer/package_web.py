"""Verify the website and the downloadable packer use a single versioned module tree."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zipfile

root = Path(__file__).resolve().parents[2]
web = root / 'tools/packer/web'
builder = [sys.executable, web.parent / 'package_web.py']

with tempfile.TemporaryDirectory() as scratch:
    site = Path(scratch) / 'site'
    bundle = Path(scratch) / 'packer.zip'
    subprocess.run([*builder, '--site', site], check=True)
    subprocess.run([*builder, '--zip', bundle], check=True)
    index = (site / 'index.html').read_text()
    prefix = re.search(r'src="(assets-[0-9a-f]{20})/app.js"', index)[1]
    for asset in ('site.js', 'style.css'):
        assert f'"{prefix}/{asset}"' in index
    for pattern in ('*.js', '*.wasm', '*.css', '*.ttf'):
        for src in web.glob(pattern):
            assert (site / prefix / src.name).read_bytes() == src.read_bytes(), src
            assert not (site / src.name).exists()
    with zipfile.ZipFile(bundle) as z:
        assert z.testzip() is None
        for f in site.rglob('*'):
            if f.is_file():
                name = 'HardRPG-Game-Packer/web/' + f.relative_to(site).as_posix()
                assert z.read(name) == f.read_bytes(), name
        assert z.getinfo('HardRPG-Game-Packer/start-linux.sh').external_attr >> 16 & 0o111
        assert z.read('HardRPG-Game-Packer/start-windows.bat')
print('Website and offline packer assets match')

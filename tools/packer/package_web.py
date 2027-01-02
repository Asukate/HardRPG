"""Stage the static Game Packer or build the offline ZIP from the same assets."""
import argparse
import hashlib
from pathlib import Path
import zipfile

ROOT = Path(__file__).resolve().parent
WEB = ROOT / 'web'
ASSETS = """
app.js audio-preview.js codec.js find.js folders.js formats.js manifest.js pack.js
queue.js rules.js site.js store-worker.js store.js worker.js zip.js
codec.wasm codec-nosimd.wasm style.css rajdhani.ttf
""".split()
PUBLIC = ['LICENSES.txt', 'emblem.svg', 'wordmark.svg', 'results.json']


def site():
    # Relative imports, worker entry points and both codecs resolve under one
    # immutable path. A query on app.js alone would leave its imports unversioned.
    assets = {name: (WEB / name).read_bytes() for name in ASSETS}
    digest = hashlib.sha256()
    for name, data in sorted(assets.items()):
        digest.update(name.encode() + b'\0' + hashlib.sha256(data).digest())
    prefix = 'assets-' + digest.hexdigest()[:20] + '/'
    page = (WEB / 'index.html').read_text(encoding='utf-8')
    for name in ('app.js', 'site.js', 'style.css'):
        page = page.replace(f'"{name}"', f'"{prefix}{name}"')
    yield 'index.html', page.encode()
    for name in PUBLIC:
        yield name, (WEB / name).read_bytes()
    for name, data in assets.items():
        yield prefix + name, data


def offline():
    for name in ('start-linux.sh', 'start-windows.bat'):
        yield name, (ROOT / name).read_bytes()
    for name in ('serve.sh', 'serve.ps1', 'README.md', 'build-wasm.sh', 'codec.cpp'):
        yield 'web/' + name, (WEB / name).read_bytes()
    for name, data in site():
        yield 'web/' + name, data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument('--site', type=Path)
    output.add_argument('--zip', type=Path)
    args = parser.parse_args()
    if args.site:
        for name, data in site():
            target = args.site / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
    else:
        with zipfile.ZipFile(args.zip, 'x') as archive:
            for name, data in offline():
                entry = zipfile.ZipInfo('HardRPG-Game-Packer/' + name)
                entry.create_system = 3
                entry.external_attr = (0o100755 if name.endswith('.sh') else 0o100644) << 16
                archive.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)


if __name__ == '__main__':
    main()

# Game Packer page

A static page that packs RPG Maker games for HardRPG inside the browser. Nothing is uploaded: the page's
Content-Security-Policy only allows its own files.

- On your own computer: `../start-windows.bat` (nothing to install) or `../start-linux.sh` (Python 3; also for a Mac).
- Start: `tools/packer/web/serve.sh`, then open <http://localhost:8790/>. Any static host works, also under a sub-path.
- `rules.js`, `formats.js`: the rules and file formats of `../hrpack.py`. A change there belongs here too;
  `tests/packer/web.sh` compares the output of both, file by file.
- `pack.js`, `worker.js`: estimate, packing and checking, in web workers.
- `queue.js`: the list of games, one packed after the other, with a fresh set of workers for each.
- `find.js`: finds the games in a folder and names what cannot be packed; the same rules as `hrpack.py --many`.
- `folders.js`: folders (Chromium on a computer) or a ZIP (phones and other browsers).
- `zip.js`: reads a game out of a ZIP, one file at a time. `store.js`, `store-worker.js`: keep the finished copy on the disk, in the
  browser's own storage, until it is saved.
- `codec.wasm`: built by `build-wasm.sh` from `codec.cpp` and `../encode.cpp`. Use libwebp
  1.3.2 or newer (this one has 1.5.0): older decoders have a known flaw (CVE-2023-4863).

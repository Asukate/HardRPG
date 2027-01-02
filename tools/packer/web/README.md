# Game Packer page

A static page that packs RPG Maker, WOLF RPG Editor and Dante 98 games for HardRPG inside the browser. Nothing is uploaded: the page's
Content-Security-Policy only allows its own files.

The footer and `hrpack.py --version` show the Game Packer version. Bump `PACKER_VERSION` in
`pack.js` and `../hrpack.py` together before publishing changes. The parity test checks both.
Use major.minor.patch independently of HardRPG and the report's `settings.version` format number.
For issue reports, use **Copy diagnostic info** under **What changed** or reopen a packed ZIP
or game folder. The button copies only the displayed summary. Older reports may lack the version,
preset, pack speed or manual key status. The page leaves missing settings unspecified.
`settings.preset` records the selected mode even if Custom matches a preset. Native overrides to
the automatic audio or picture settings count as Custom. `settings.manual_key_used` indicates that
a manual key was applied for this pack. It does not indicate how many assets changed. No key is saved.

Pack speed applies to all waiting games and is recorded as `settings.pack_speed` (standard,
fast or max). Fast trades some compression for speed. CPU usage controls the worker count
on desktop. Both controls are available in game details and in the list.

Use `python3 tools/packer/package_web.py --zip OUTPUT.zip` from the repository root to
build an offline bundle. The website build uses the same script with `--site`. Keep the
generated asset directory together so workers and codecs use the same build.

- On your own computer: `../start-windows.bat` (nothing to install) or `../start-linux.sh` (Python 3; also for a Mac).
- Start: `tools/packer/web/serve.sh`, then open <http://localhost:8790/>. Any static host works, also under a sub-path.
- `rules.js`, `formats.js`: the rules and file formats of `../hrpack.py`. A change there belongs here too;
  `tests/packer/web.sh` compares the output of both, file by file.
- `pack.js`, `worker.js`: estimate, packing and checking, in web workers.
- `queue.js`: the list of games, one packed after the other, with a fresh set of workers for each.
- `find.js`: finds the games in a folder and names what cannot be packed; the same rules as `hrpack.py --many`.
- `folders.js`: folders (Chromium on a computer) or a ZIP (phones and other browsers).
- `zip.js`: reads a game out of a ZIP, one file at a time. `store.js`, `store-worker.js`: keep the finished copy on the disk, in the
  browser's own storage, until explicitly removed or the page closes.
- `codec.wasm`: built by `build-wasm.sh` from `codec.cpp` and `../encode.cpp`. Use libwebp
  1.3.2 or newer (this one has 1.5.0): older decoders have a known flaw (CVE-2023-4863).

## Safety and estimates

When a destination exists, **Keep both** writes a numbered sibling. **Skip** leaves the job out.
Cancellation cleans up only paths created by this job. A previous copy, including its saves, stays in place.
An interrupted copy can be recognized by its marker. Check its contents before manually removing it.

**Save ZIP** requests a download. Browser download links give the page no reliable completion signal.
A finished ZIP therefore stays available until the user confirms **Remove ZIP** or closes the page.
Clear finished skips ZIPs. If storage fills up, check that the download completed before removing it.

The queue estimates one game at a time while idle. Each row shows three sample-based sizes.
The totals include waiting games and honor individual quality overrides. The estimates exclude
ZIP overhead. The actual archive size is shown on the download link. Starting a pack takes priority
over unfinished estimates.

File counts refer to the game folder after extraction. Each estimate includes loose files,
rebuilt archives, the report and, when used, the index and estimated number of data volumes.
The volume count can change with compression, alignment and duplicate files. Finished rows
show the actual counts from the report.

If a sampled picture or sound has an RPG Maker encryption header and no readable key is
available, the page explains why the file stays unchanged. The sizes and counts accompanying
that warning are based on filename extensions. They are not a count of verified headers.

**Compare audio** groups tracks and sound effects. Select a file and prepare it on demand.
The worker runs the same conversion as packing. The original and packed versions stay in
local Blob URLs until the selection changes or the game closes. Supported sources are
unencrypted WAV, Ogg and, where the engine supports conversion, MP3 files. Preview limits
are 8 MiB per file on phones and 32 MiB on desktops. These limits do not change packing.
Playback requires browser support for the source codec and Ogg Vorbis.

Custom combines separate picture and sound settings for one game. The estimates reuse
the sampled audio and picture sizes from the three presets. Uncheck audio compression
to keep the original audio. Manual keys belong to one queued game in memory only.

The packer also applies lossless Vita optimizations in all modes:
- Files inside `hardrpg.p00` are ordered by access locality (boot/core data, HUD/UI/SE,
  maps in numeric order, scene art, streaming audio last).
- MV/MZ `data/*.json` files (except `System.json`) have whitespace outside strings stripped.
- Fonts stay byte-for-byte intact, including embedded bitmaps, shaping tables and hinting.
- Pre-pack estimates include 64 KiB memory-card allocation totals across all engines and
  warn about loose files sitting more than 9 folders deep.
- Videos keep their original format and size.

## Browser regressions

Use Node 22 or later, Python 3 and Playwright with Chromium, Firefox and WebKit installed.
Set CHROMIUM to a Chromium executable if it is outside /usr/bin. Install Playwright in a local
test directory if needed and point NODE_PATH at its node_modules. The browser tests use temporary
profiles and generated games only.

Run these from the repository root with the dependencies described in tests/packer/web.sh.

```sh
# Chromium folder tests and all three engines against the PC baseline
CROSS_BROWSER=1 bash tests/packer/web.sh

# Also exercise a 257 MiB compressed input and a real ZIP64 download
# with a member larger than 4 GiB. Allow at least 12 GiB of scratch space.
CROSS_BROWSER=1 LARGE=1 bash tests/packer/web.sh
```

For just the cross-engine smoke tests, start tools/packer/web/serve.sh in another terminal,
then run the following with a local scratch directory.

```sh
node tests/packer/browsers.cjs http://127.0.0.1:8790/ "$(mktemp -d)"
```

The last optional argument selects chromium, firefox or webkit. A Playwright WebKit run does
not validate download handling in Safari on an iPhone. Check actual hardware separately.

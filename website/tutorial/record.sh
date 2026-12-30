#!/usr/bin/env bash
# Records the picture tutorials: website/tutorial/record.sh WORK_FOLDER     writes website/public/app/{pack-pc,pack-zip,pack-phone,install}.mp4
# WORK_FOLDER/games has one real game as a folder and as a ZIP (GAME, default "Look Outside"); capture.mjs packs it on the real page.
# WORK_FOLDER/stage has the other real screens, all taken beforehand: gh.png (the release page), w-*.png (Windows Explorer), s-*.png (VitaShell),
# l0 to l6.png (the launcher, scripts/preview-native-launcher.py), live.png and playing.png. STILLS=1 only draws one picture per step.
set -euo pipefail
work=$(realpath -m "$1"); here=$(realpath "$(dirname "$0")"); cd "$here/../.."; game=${GAME:-Look Outside}; www="$work/www"; mkdir -p "$www" "$work/stills"
for l in packer:tools/packer/web site:website/public; do ln -sfn "$PWD/${l#*:}" "$www/${l%%:*}"; done; ln -sfn "$work/stage" "$www/stage"
python3 -m http.server 8809 --bind 127.0.0.1 -d "$www" 2> /dev/null & server=$!; trap 'kill $server' EXIT; sleep 1
if [ ! -f "$work/stage/rects.json" ]; then
  node "$here/capture.mjs" http://localhost:8809/packer/index.html "$work/games" "$work/stage" "$game" pc & a=$!
  node "$here/capture.mjs" http://localhost:8809/packer/index.html "$work/games" "$work/stage" "$game" zip & z=$!
  node "$here/capture.mjs" http://localhost:8809/packer/index.html "$work/games" "$work/stage" "$game" phone; wait $a; wait $z
  python3 -c 'import json, sys; d = sys.argv[1]; json.dump({k: v for n in ("pc", "zip", "phone") for k, v in json.load(open(f"{d}/rects-{n}.json")).items()}, open(d + "/rects.json", "w"))' "$work/stage"
fi
cp "$here/stage.html" "$work/stage/"; jobs=()
for kind in ${KINDS:-pack-pc pack-zip pack-phone install}; do (
  node "$here/frames.mjs" "http://localhost:8809/stage/stage.html?kind=$kind" "$work/$kind.mkv" "$work/stills/$kind"
  [ -n "${STILLS:-}" ] || ffmpeg -v error -y -i "$work/$kind.mkv" -c:v libx264 -preset slow -crf 23 -pix_fmt yuv420p -movflags +faststart "website/public/app/$kind.mp4"
) & jobs+=($!); done
for j in "${jobs[@]}"; do wait "$j"; done

#!/usr/bin/env bash
# Tests the packer's page (tools/packer/web) in a headless Chromium against the PC tool, with made-up games.
# Needs what run.sh needs, ffmpeg, Node 22+, Chromium, and bwrap for the full disk.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/hrpack-web-XXXXXX")
trap 'kill "$server" 2>/dev/null || true; rm -rf -- "$work"' EXIT
tools/packer/build.sh "$work/encode.so"
export HRPACK_LIB="$work/encode.so"
mkdir "$work/games" "$work/pc"
python3 tests/packer/demo.py "$work/games"
for g in "Paper Lanterns" "Lantern Keeper"; do for m in lossless balanced small; do
    [ $m = lossless ] && s=keep || s=$m
    python3 tools/packer/hrpack.py "$work/games/$g" "$work/pc/$g-$m" --pictures $m --sound $s >/dev/null
done; done
for m in lossless small; do   # one game is damaged, so this ends with an error
    [ $m = lossless ] && s=keep || s=$m
    python3 tools/packer/hrpack.py --many "$work/pc/many-$m" "$work/games" --pictures $m --sound $s >/dev/null || true
done
python3 tests/packer/package_web.py
node tests/packer/order-test.mjs
port=${PORT:-8791}
python3 -m http.server "$port" --bind 127.0.0.1 -d tools/packer/web 2>/dev/null & server=$!
sleep 1
node tests/packer/web-test.mjs "http://localhost:$port/?workers=4" "$work" "${1:-}"
if [[ ${CROSS_BROWSER:-0} == 1 ]]; then
    PACKER_BASELINE="$work" node tests/packer/browsers.cjs "http://127.0.0.1:$port/" "$work"
fi

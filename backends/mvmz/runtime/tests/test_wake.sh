#!/usr/bin/env bash
# Long music and films when the console sleeps. The film part needs FFmpeg's headers.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/mvmz-wake-XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
webm=()
if pkg-config --exists libavformat libavcodec libswresample libavutil; then
    webm=(-DTEST_WEBM src/webm_movie.cpp $(pkg-config --cflags --libs libavformat libavcodec libswresample libavutil))
else echo "film part skipped: no FFmpeg headers"; fi
printf '#define DR_MP3_IMPLEMENTATION\n#include "dr_mp3.h"\n' > "$work/mp3.cpp"
"${CXX:-c++}" -std=c++17 -O1 -g -fsanitize=address,undefined -ffunction-sections -fdata-sections \
    -Wl,--gc-sections -Wl,--wrap=pread -Wl,--wrap=open -Wl,--wrap=usleep -Isrc -Ithird_party/stb \
    tests/test_wake.cpp src/host_fs.cpp "$work/mp3.cpp" "${webm[@]}" -lpng -lwebp -lzstd -pthread -o "$work/test"
make() { ffmpeg -nostdin -loglevel error "$@"; }
noise='anoisesrc=sample_rate=44100:seed=17:duration=12'
make -f lavfi -i "$noise" -ac 2 -c:a libvorbis -q:a 6 "$work/t.ogg"
make -f lavfi -i "$noise" -ac 2 -c:a pcm_s16le -f wav "$work/w.ogg"
make -f lavfi -i "$noise" -ac 2 -c:a libmp3lame -b:a 192k "$work/t.mp3"
make -f lavfi -i "testsrc2=size=320x180:rate=15:duration=6" -f lavfi -i "$noise" -t 6 -c:v libvpx -b:v 1500k -c:a libvorbis "$work/t.webm"
mkdir "$work/data"
python3 - "$work" <<'PY'
import sys
from pathlib import Path
p = Path(sys.argv[1]); key = bytes(range(16))
(p/'data/System.json').write_text('{"encryptionKey":"' + key.hex() + '"}')
d = (p/'t.ogg').read_bytes()
(p/'t.rpgmvo').write_bytes(b'RPGMV\0\0\0\0\x03\x01\0\0\0\0\0' + bytes(a ^ b for a, b in zip(d, key)) + d[16:])
PY
"$work/test" "$work"

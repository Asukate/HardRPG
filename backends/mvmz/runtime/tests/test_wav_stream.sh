#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/fh-wav-XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -fsanitize=address,undefined \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Isrc -Ithird_party/stb tests/test_wav_stream.cpp src/host_fs.cpp \
    -lpng -lwebp -lzstd -pthread -o "$work/test"
mkdir -p "$work/data"
tracks=()
for f in u8:1:22050 s16le:2:44100 s24le:2:44100 s24le:1:48000 s32le:2:48000 f32le:2:44100; do
    IFS=: read -r fmt ch rate <<<"$f"
    n=$fmt-$ch
    ffmpeg -nostdin -loglevel error -f lavfi -i "anoisesrc=sample_rate=$rate:seed=5:amplitude=0.8:duration=4" \
        -ac "$ch" -c:a "pcm_$fmt" -f wav "$work/$n.ogg"
    tracks+=("$n.ogg" "$n.rpgmvo")
done
python3 - "$work" <<'PY'
import struct, sys
from pathlib import Path
p = Path(sys.argv[1]); key = bytes(range(16))
(p/'data/System.json').write_text('{"encryptionKey":"' + key.hex() + '"}')
for f in p.glob('*.ogg'):
    d = f.read_bytes(); at = 12
    while d[at:at+4] != b'data':
        if d[at:at+4] == b'fmt ':
            kind, ch, rate, _, _, bits = struct.unpack('<HHIIHH', d[at+8:at+24])
            if kind == 0xfffe: kind = struct.unpack('<H', d[at+32:at+34])[0]
        at += 8 + struct.unpack('<I', d[at+4:at+8])[0]
    d2 = d[at+8:]; w = bits//8; out = []
    for i in range(0, len(d2)//(w*ch)*w*ch, w*ch):
        fr = []
        for c in range(min(ch, 2)):
            s = d2[i+c*w:i+c*w+w]
            if kind == 3: v = max(-32768, min(32767, int(struct.unpack('<f', s)[0]*32767)))
            elif bits == 8: v = (s[0]-128)*256
            else: v = int.from_bytes(s, 'little', signed=True) >> (bits-16)
            fr.append(v)
        out += fr if ch > 1 else fr*2
    raw = struct.pack(f'<{len(out)}h', *out)
    enc = bytes(a ^ b for a, b in zip(d, key)) + d[16:]
    r = f.with_suffix('.rpgmvo'); r.write_bytes(b'RPGMV\0\0\0\0\x03\x01\0\0\0\0\0' + enc)
    Path(str(f)+'.raw').write_bytes(raw); Path(str(r)+'.raw').write_bytes(raw)
PY
"$work/test" "$work" "${tracks[@]}"

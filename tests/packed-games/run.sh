#!/usr/bin/env bash
# Tests of what reads packed games: hardrpg.pak, HPIC and WebP pictures, in the MV/MZ runtime and the RGSS image code.
# Needs C and C++17 compilers, libpng, libwebp, libzstd, FreeType, ffmpeg, Python with zstandard, numpy and Pillow.
set -euo pipefail
cd "$(dirname "$0")/../.."
# MADE=folder: games made before, for a computer without the Python modules
cmp backends/mvmz/runtime/src/hpic.h deps/vendor/vita-sdl2-shim/src/hpic.h
work=$(mktemp -d "${TMPDIR:-/tmp}/packed-games-XXXXXX")
trap 'rm -rf -- "$work"' EXIT
if [[ -n ${MADE:-} ]]; then cp -r "$MADE/." "$work"; sed -i "s|\t$(cat "$MADE/made-in")/|\t$work/|" "$work/files.txt" "$work/pictures.txt"; else python3 tests/packed-games/make.py "$work"; fi & made=$!
"${CXX:-c++}" -std=c++17 -O1 -g -fsanitize=address,undefined -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Ibackends/mvmz/runtime/src -Ibackends/mvmz/runtime/third_party/stb tests/packed-games/reader.cpp \
    backends/mvmz/runtime/src/host_fs.cpp -lpng -lwebp -lzstd -pthread -o "$work/reader" & built=$!
shim=deps/vendor/vita-sdl2-shim
cflags=(-std=c99 -g -O1 -ffunction-sections -fdata-sections -fsanitize=address,undefined -I$shim/include/SDL2 -I$shim/include $(pkg-config --cflags freetype2 libpng libwebp))
"${CC:-cc}" "${cflags[@]}" -DWebPDecode=test_webp_decode -c $shim/src/SDL_vita_stubs.c -o "$work/shim.o"
"${CC:-cc}" "${cflags[@]}" tests/packed-games/rgss.c "$work/shim.o" -Wl,--gc-sections -lm $(pkg-config --cflags --libs freetype2 libpng libwebp libzstd) -o "$work/rgss"
wait $made; wait $built
export ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1
for game in loose packed; do "$work/reader" "$work/$game" files "$work/files.txt"; done
HRPG_NO_PACKED=1 "$work/reader" "$work/loose" files "$work/files.txt" > /dev/null
"$work/reader" "$work/packed" pictures "$work/pictures.txt"
"$work/reader" "$work/loose" ordinary 2>/dev/null
[[ $(HRPG_NO_PACKED=1 "$work/reader" "$work/packed" problem 2>/dev/null) == "packed games are switched off" ]]
"$work/reader" "$work/packed" sounds "$work/loose"
for game in "$work"/broken/*/; do printf '%-20s ' "$(basename "$game")"; "$work/reader" "${game%/}" problem 2>/dev/null; done
if "$work/reader" "$work/flipped" files "$work/files.txt" > "$work/log" 2>&1; then echo "a changed byte went unnoticed"; exit 1; fi
[[ $(grep -c '^FAIL' "$work/log") == 1 ]] && grep -q '^FAIL data/CommonEvents.json unreadable' "$work/log" && grep -q 'a file in hardrpg.p.. is damaged). Copy it' "$work/log"
"$work/reader" "$work/packed" sleep "$work/files.txt" 2> "$work/log" || { grep -v "opened again" "$work/log" | head -20; exit 1; }
"$work/reader" "$work/packed" misc
"$work/reader" "$work/packed" saves
for start in 1 2; do "$work/reader" "$work/sized" itself "$work/files.txt"; done     # the second start has everything again
"$work/rgss" "$work/pictures.txt" "$work/loose"
echo "packed games: all checks passed"

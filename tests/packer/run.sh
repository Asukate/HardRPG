#!/usr/bin/env bash
# Tests of the game packer and of what reads its files. Needs a C++17 compiler, libpng, libwebp, libzstd,
# Python with zstandard, numpy and Pillow; ffmpeg for the sound part.
set -euo pipefail
cd "$(dirname "$0")/../.."
cmp backends/mvmz/runtime/src/hpic.h deps/vendor/vita-sdl2-shim/src/hpic.h
work=$(mktemp -d "${TMPDIR:-/tmp}/hrpack-test-XXXXXX")
trap 'rm -rf -- "$work"' EXIT
tools/packer/build.sh "$work/encode.so"
"${CXX:-c++}" -std=c++17 -O1 -g -fsanitize=address,undefined -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Ibackends/mvmz/runtime/src -Ibackends/mvmz/runtime/third_party/stb tests/packer/reader.cpp \
    backends/mvmz/runtime/src/host_fs.cpp -lpng -lwebp -lzstd -pthread -o "$work/reader"
HRPACK_LIB="$work/encode.so" python3 tests/packer/packer.py "$work"
HRPACK_LIB="$work/encode.so" python3 tests/packer/middle.py
mkdir "$work/testcopy" && HRPACK_LIB="$work/encode.so" python3 tests/packer/testcopy.py "$work/testcopy"
mkdir "$work/list" && HRPACK_LIB="$work/encode.so" python3 tests/packer/demo.py "$work/list/games" && HRPACK_LIB="$work/encode.so" python3 tests/packer/many.py "$work/list"
python3 tests/packer/sizes.py

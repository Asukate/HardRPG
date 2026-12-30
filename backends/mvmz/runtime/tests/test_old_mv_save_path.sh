#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/fh-save-XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -fsanitize=address,undefined \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Isrc -Ithird_party/stb tests/test_old_mv_save_path.cpp src/host_fs.cpp \
    -lpng -lwebp -lzstd -pthread -o "$work/test"
"$work/test" "$work/game"

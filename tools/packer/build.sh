#!/usr/bin/env bash
# Builds the packer's picture encoder (needs a C++17 compiler, libwebp, libzstd).
set -euo pipefail
cd "$(dirname "$0")/../.."
out=${1:-tools/packer/encode.so}
"${CXX:-c++}" -O3 -std=c++17 -shared -fPIC -Wall -Ibackends/mvmz/runtime/src \
    -Ideps/dr_libs -isystem backends/mvmz/runtime/third_party/stb tools/packer/encode.cpp \
    -lwebp -lsharpyuv -lzstd -lvorbisfile -lvorbisenc -lvorbis -logg -o "$out.tmp$$"
mv "$out.tmp$$" "$out"

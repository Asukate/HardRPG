#!/usr/bin/env bash
# Builds codec.wasm with Zig (it brings a C++ compiler and a C library for WebAssembly).
#   WEBP_SRC, ZSTD_SRC, OGG_SRC, VORBIS_SRC: unpacked sources of libwebp (1.3.2 or newer: CVE-2023-4863), zstd, libogg and libvorbis
set -euo pipefail
cd "$(dirname "$0")/../../.."
: "${WEBP_SRC:?}" "${ZSTD_SRC:?}" "${OGG_SRC:?}" "${VORBIS_SRC:?}"
work=$(mktemp -d "${TMPDIR:-/tmp}/hrpack-wasm-XXXXXX")
trap 'rm -rf -- "$work"' EXIT
flags=(-target wasm32-wasi -O3 -msimd128 -DNDEBUG -DZSTD_DISABLE_ASM -I"$WEBP_SRC" -I"$WEBP_SRC/src" -I"$ZSTD_SRC/lib"
    -I"$OGG_SRC/include" -I"$VORBIS_SRC/include" -I"$VORBIS_SRC/lib" -I"$work/include" -w)
mkdir -p "$work/include/ogg"
[ -e "$OGG_SRC/include/ogg/config_types.h" ] || cat > "$work/include/ogg/config_types.h" <<'H'
#include <stdint.h>
typedef int16_t ogg_int16_t; typedef uint16_t ogg_uint16_t; typedef int32_t ogg_int32_t;
typedef uint32_t ogg_uint32_t; typedef int64_t ogg_int64_t; typedef uint64_t ogg_uint64_t;
H
mapfile -t sources < <(ls "$WEBP_SRC"/src/{dec,dsp,enc,utils}/*.c "$ZSTD_SRC"/lib/{common,compress,decompress}/*.c \
    "$OGG_SRC"/src/*.c "$VORBIS_SRC"/lib/*.c; ls "$WEBP_SRC"/sharpyuv/*.c 2>/dev/null || true)
names=(hp_alloc hp_free hp_probe hp_picture hp_decode hp_shown hp_rgss hp_zstd hp_unzstd hp_inflate hp_ogg hp_audio)
build_one() {
    local out_name=$1; shift
    local extra=("$@")
    local bdir="$work/obj-$out_name"
    mkdir -p "$bdir"
    local base_flags=(-target wasm32-wasi -O3 "${extra[@]}" -DNDEBUG -DZSTD_DISABLE_ASM -I"$WEBP_SRC" -I"$WEBP_SRC/src" -I"$ZSTD_SRC/lib"
        -I"$OGG_SRC/include" -I"$VORBIS_SRC/include" -I"$VORBIS_SRC/lib" -I"$work/include" -w)
    local i=0
    for s in "${sources[@]}"; do
        case ${s##*/} in psytune.c|barkmel.c|tone.c) continue;; esac
        i=$((i + 1))
        printf '%q ' zig cc "${base_flags[@]}" -c "$s" -o "$bdir/$i.o"; echo
    done | xargs -P "${JOBS:-8}" -d '\n' -n 1 bash -c
    zig c++ "${base_flags[@]}" -std=c++17 -fno-exceptions -fno-rtti -mexec-model=reactor -Ibackends/mvmz/runtime/src \
        -Ideps/dr_libs -isystem backends/mvmz/runtime/third_party/stb tools/packer/web/codec.cpp "$bdir"/*.o \
        "${names[@]/#/-Wl,--export=}" -Wl,-z,stack-size=1048576 -s -o "$work/$out_name"
    mv "$work/$out_name" "tools/packer/web/$out_name"
    ls -l "tools/packer/web/$out_name"
}
build_one codec.wasm -msimd128
build_one codec-nosimd.wasm -mno-simd128

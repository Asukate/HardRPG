#!/usr/bin/env python3
"""Plain letters in a symbol font (Wingdings and the like) draw its symbols.

Such fonts have no Unicode table, only a (3, 0) one with the glyphs at
U+F020-F0FF. Windows looks plain characters up there; HardRPG drew boxes
(issue 106). The symbol font here is Liberation Sans with its table replaced.
"""
from pathlib import Path
import os
import shlex
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

PREAMBLE = r'''
#include <SDL.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_STROKER_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_TAGS_H
#include FT_ADVANCES_H
#include FT_BITMAP_H
#include FT_SIZES_H
#include <algorithm>
#include <vector>
#include <list>
#include <new>
#include <string>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#define TTF_STYLE_NORMAL 0
#define TTF_STYLE_BOLD 1
#define TTF_STYLE_ITALIC 2
struct TTF_Font;
extern "C" TTF_Font *TTF_OpenFontRW(SDL_RWops *, int, int);
struct FrameProfile { enum {TtfMeasure,TtfRaster}; struct Scope {explicit Scope(int){}}; };
static void vitaDiagLog(const char *, const char *, ...) {}
static bool vitaDiagTextProfileEnabled() {return false;}
static uint64_t sceKernelGetSystemTimeWide() {return 0;}
'''

CHECKS = r'''
static int failures = 0;
static void check(bool ok, const std::string &what) { printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str()); failures += !ok; }
static int inkOf(TTF_Font *f, const char *text) {
 SDL_Surface *s = vita_ttf_render(f, text, SDL_Color{255, 255, 255, 255});
 if (!s) return -1;
 long sum = 0;
 for (int y = 0; y < s->h; ++y) for (int x = 0; x < s->w; ++x) {
  Uint32 px = *reinterpret_cast<Uint32 *>(static_cast<Uint8 *>(s->pixels) + y * s->pitch + x * 4);
  Uint8 r, g, b, a; SDL_GetRGBA(px, s->format, &r, &g, &b, &a); sum += a;
 }
 SDL_FreeSurface(s);
 return (int)(sum / 255);
}
static TTF_Font *open(const char *path, int size) {
 return TTF_OpenFontRW(SDL_RWFromFile(path, "rb"), 1, size);
}
static int width(TTF_Font *f, const char *text) { return vita_ttf_text_width(f, vita_ttf_decode_utf8(text)); }

int main(int argc, char **argv) {
 if (argc != 3 || !vita_ttf_ensure_library()) return 2;
 TTF_Font *plain = open(argv[1], 20), *symbol = open(argv[2], 20);
 if (!plain || !symbol) return 2;
 for (const char *text : {"A", "Hello, 123", "\xc3\xa9"}) {
  const int want = inkOf(plain, text), got = inkOf(symbol, text);
  check(want > 0 && got == want, std::string(text) + " draws the symbol font's glyphs (ink " + std::to_string(got) + " vs " + std::to_string(want) + ")");
  check(width(symbol, text) == width(plain, text), std::string(text) + " has their widths");
 }
 check(inkOf(symbol, "\xef\x81\x81") == inkOf(plain, "A"), "U+F041 itself still works");
 const int kana = inkOf(symbol, "\xe3\x81\x82");
 check(kana > 0 && kana != inkOf(symbol, "\x01"), "other missing characters still come from the CJK font");
 TTF_CloseFont(plain); TTF_CloseFont(symbol);
 for (VitaTtfBlob &blob : vita_ttf_blobs) free(blob.data);
 printf(failures ? "FAILED (%d)\n" : "all passed\n", failures);
 return failures ? 1 : 0;
}
'''


def symbol_copy(source, target):
    """`source` with only a symbol table: U+0020-00FF moved to U+F020-F0FF."""
    data = source.read_bytes()
    count = struct.unpack_from(">H", data, 4)[0]
    tables = {data[12 + 16 * i:16 + 16 * i]: struct.unpack_from(">II", data, 20 + 16 * i) for i in range(count)}
    offset, _ = tables[b"cmap"]
    glyphs = {}
    for i in range(struct.unpack_from(">H", data, offset + 2)[0]):
        platform, encoding, sub = struct.unpack_from(">HHI", data, offset + 4 + 8 * i)
        sub += offset
        if (platform, encoding) != (3, 1) or struct.unpack_from(">H", data, sub)[0] != 4:
            continue
        segments = struct.unpack_from(">H", data, sub + 6)[0] // 2
        end, start = sub + 14, sub + 16 + 2 * segments
        delta, ranges = start + 2 * segments, start + 4 * segments
        for char in range(0x20, 0x100):
            for seg in range(segments):
                if char > struct.unpack_from(">H", data, end + 2 * seg)[0]:
                    continue
                first = struct.unpack_from(">H", data, start + 2 * seg)[0]
                if char >= first:
                    shift = struct.unpack_from(">H", data, delta + 2 * seg)[0]
                    at = ranges + 2 * seg
                    skip = struct.unpack_from(">H", data, at)[0]
                    glyph = struct.unpack_from(">H", data, at + skip + 2 * (char - first))[0] if skip else char
                    glyphs[char] = (glyph + shift) & 0xFFFF if glyph else 0
                break
    assert glyphs.get(0x41), "no Unicode table read"
    ids = [glyphs.get(c, 0) for c in range(0x20, 0x100)]
    sub = struct.pack(">HHHHHHH", 4, 32 + 2 * len(ids), 0, 4, 4, 1, 0)
    sub += struct.pack(">HHHHHHHHH", 0xF0FF, 0xFFFF, 0, 0xF020, 0xFFFF, 0, 1, 4, 0)
    sub += struct.pack(">%dH" % len(ids), *ids)
    out = bytearray(data)
    while len(out) % 4:
        out.append(0)
    new = struct.pack(">HHHHI", 0, 1, 3, 0, 12) + sub
    index = next(i for i in range(count) if data[12 + 16 * i:16 + 16 * i] == b"cmap")
    struct.pack_into(">II", out, 20 + 16 * index, len(out), len(new))
    target.write_bytes(bytes(out) + new)


def main():
    source = (ROOT / "src/vita_stubs.cpp").read_text()
    backend = source[source.index("struct TTF_Font\n"):source.index("/* =================================================================\n * pixman")]
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "sdl2", "freetype2"], text=True))
    latin, cjk = ROOT / "assets/liberation.ttf", ROOT / "assets/wqymicrohei.ttf"
    with tempfile.TemporaryDirectory(prefix="hardrpg-symbol-font-") as name:
        symbol = Path(name, "symbol.ttf")
        symbol_copy(latin, symbol)
        cpp = Path(name, "symbol.cpp")
        cpp.write_text(PREAMBLE + backend + CHECKS)
        exe = Path(name, "symbol")
        subprocess.run(["c++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", str(cpp), *flags,
                        "-o", str(exe)], check=True)
        env = dict(os.environ, HARDRPG_CJK_FALLBACK_FONT=str(cjk))
        return subprocess.run([str(exe), str(latin), str(symbol)], env=env).returncode


if __name__ == "__main__":
    raise SystemExit(main())

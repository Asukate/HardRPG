#ifndef MKXP_PLAYER_H
#define MKXP_PLAYER_H
/* Games made for mkxp-z (most Pokemon Essentials games since v19, Reborn, Desolation) bring that
 * player as their Game.exe, and lay their text out with its font sizes. Players before 2.4 open a
 * font of size N at N * 0.9 pixels per em; the original RGSS players and mkxp-z 2.4 fit N to the
 * height of the font's cell, which is up to 20% larger. Pokemon Emerald's font at 36 is 30 pixels
 * high in Reborn's own player and 36 in RGSS, which cut y and g off at the bottom of a 32 pixel line.
 * The generation shows in the names of the settings the player knows. */
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace MkxpPlayer {
enum Kind { None = 0, Old = 1, New = 2 };

/* Reads only the constant data of the program: 2 to 10 MB of a file of up to 40. */
inline Kind detect(const char *exe)
{
    FILE *f = fopen(exe, "rb");
    if (!f)
        return None;
    std::vector<char> io(65536), buf(65536 + 64);
    setvbuf(f, io.data(), _IOFBF, io.size());
    Kind kind = None;
    unsigned char h[4096] = {0};
    const size_t got = fread(h, 1, sizeof(h), f);
    auto u16 = [&](size_t at) { return at + 2 <= got ? uint32_t(h[at] | h[at + 1] << 8) : 0u; };
    auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
    const size_t pe = u32(0x3c);
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    /* RPG Maker's own players are smaller than 1 MB. */
    if (size > 4 * 1024 * 1024 && h[0] == 'M' && h[1] == 'Z' && pe < 2048 && !memcmp(h + pe, "PE\0\0", 4)) {
        const size_t table = pe + 24 + u16(pe + 20);
        bool mkxpz = false, newer = false;
        for (uint32_t i = 0; i < u16(pe + 6) && i < 24 && !newer; ++i) {
            const size_t s = table + 40 * i;
            if (s + 40 > got || memcmp(h + s, ".rdata\0\0", 8))
                continue;
            size_t left = std::min<size_t>(u32(s + 16), 16 * 1024 * 1024), keep = 0;
            if (fseek(f, long(u32(s + 20)), SEEK_SET))
                break;
            while (left && !newer) {
                const size_t n = fread(buf.data() + keep, 1, std::min<size_t>(left, 65536), f);
                if (!n)
                    break;
                left -= n;
                auto has = [&](const char *t) {
                    const size_t l = strlen(t);
                    return std::search(buf.data(), buf.data() + keep + n, t, t + l) != buf.data() + keep + n;
                };
                mkxpz = mkxpz || has("mkxp-z");
                newer = has("fontHeightReporting");
                const size_t all = keep + n;
                keep = std::min<size_t>(all, 32);
                memmove(buf.data(), buf.data() + all - keep, keep);
            }
        }
        kind = newer ? New : mkxpz ? Old : None;
    }
    fclose(f);
    return kind;
}
}
#endif

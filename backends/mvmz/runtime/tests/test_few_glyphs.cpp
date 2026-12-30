// A letter from another font: read alone (canvas2d.cpp, loadFewGlyphs) it is
// drawn as from the whole file, also after so many that the whole file is read.
// args: font with only digits, any TrueType font
#include "canvas2d.h"
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>

static std::string utf8(uint32_t c) {
    std::string s;
    if (c < 0x80) s += (char)c;
    else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
    else { s += (char)(0xE0 | c >> 12); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
    return s;
}
int main(int argc, char **argv) {
    assert(argc == 3);
    int drawn = 0;
    const std::string few = "Few", whole = "Whole";
    {
        canvas2d::loadFont(few, argv[1]);
        canvas2d::addFallbackFont(argv[2]);
        std::vector<std::vector<dom::RGBA>> shots;
        std::vector<float> widths;
        for (int pass = 0; pass < 2; pass++) {
            if (pass) { canvas2d::loadFont("File", argv[2]); canvas2d::loadFont(whole, argv[1]); }
            size_t n = 0;
            for (uint32_t c : {0x27A4u, 0x41u, 0xE9u, 0xC5u, 0xF1u, 0x2192u, 0x3042u, 0x65E5u, 0xA0u, 0x3000u, 0x266Au,
                               0x100u, 0x101u, 0x102u, 0x103u, 0x104u, 0x105u, 0x106u, 0x107u, 0x108u, 0x109u, 0x10Au, 0x10Bu,
                               0x391u, 0x392u, 0x393u, 0x394u, 0x395u, 0x396u, 0x397u, 0x398u, 0x399u, 0x39Au, 0x39Bu, 0x39Cu,
                               0x410u, 0x411u, 0x412u, 0x413u, 0x414u, 0x415u, 0x416u, 0x417u, 0x418u, 0x419u, 0x41Au, 0x41Bu,
                               0x42u, 0x43u, 0x44u, 0x45u, 0x46u, 0x47u, 0x48u, 0x49u, 0x4Au, 0x4Bu, 0x4Cu, 0x4Du, 0x4Eu, 0x4Fu}) {
                dom::Canvas k;
                canvas2d::createCanvas(&k, 60, 60);
                k.state.font = "32px " + (pass ? whole : few);
                const float w = canvas2d::measureText(&k, utf8(c));
                canvas2d::fillText(&k, utf8(c), 10, 40, -1);
                canvas2d::strokeText(&k, utf8(c), 10, 40, -1);
                if (!pass) { shots.push_back(k.pixels); widths.push_back(w); }
                else {
                    if (widths[n] != w) std::printf("U+%04X: %g wide alone, %g from the file\n", (unsigned)c, widths[n], w);
                    assert(widths[n] == w);
                    assert(std::memcmp(shots[n].data(), k.pixels.data(), k.pixels.size() * sizeof(dom::RGBA)) == 0);
                    for (const dom::RGBA &p : k.pixels) if (p.a) { drawn++; break; }
                }
                n++;
            }
        }
    }
    assert(drawn > 20);
    std::printf("few glyphs OK (%d drawn)\n", drawn);
    return 0;
}

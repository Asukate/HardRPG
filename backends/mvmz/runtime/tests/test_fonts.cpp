// Font files, stylesheet faces, stand-in glyphs and squeezed text of Canvas2D.
// g++ -std=c++17 -O1 -I src -I <stb dir> tests/test_fonts.cpp src/canvas2d.cpp ... -lz -o t
// ./t <a TrueType font with the ASCII letters> <work dir>
#undef NDEBUG
#include "canvas2d.h"
#include "font_file.h"
#include <cassert>
#include <cmath>
#include <cstdlib>

static void put(const std::string &p, const std::vector<uint8_t> &b) {
    FILE *f = fopen(p.c_str(), "wb"); assert(f); fwrite(b.data(), 1, b.size(), f); fclose(f);
}
static void be(std::vector<uint8_t> &o, uint32_t v, int n) { while (n--) o.push_back((uint8_t)(v >> (n * 8))); }

// sfnt -> WOFF; the first table is stored unpacked, as small ones are.
static std::vector<uint8_t> toWoff(const std::vector<uint8_t> &t) {
    const uint32_t n = font_file::be16(&t[4]);
    std::vector<uint8_t> dir, body;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *e = &t[12 + i * 16];
        const uint32_t at = font_file::be32(e + 8), size = font_file::be32(e + 12);
        std::vector<uint8_t> z(compressBound(size));
        uLongf zn = z.size();
        compress(z.data(), &zn, &t[at], size);
        if (i == 0 || zn >= size) { z.assign(t.begin() + at, t.begin() + at + size); zn = size; }
        dir.insert(dir.end(), e, e + 4);
        be(dir, 44 + n * 20 + (uint32_t)body.size(), 4); be(dir, (uint32_t)zn, 4); be(dir, size, 4);
        dir.insert(dir.end(), e + 4, e + 8);
        body.insert(body.end(), z.begin(), z.begin() + zn);
        while (body.size() & 3) body.push_back(0);
    }
    std::vector<uint8_t> o = {'w', 'O', 'F', 'F'};
    o.insert(o.end(), t.begin(), t.begin() + 4);
    be(o, 44 + (uint32_t)(dir.size() + body.size()), 4); be(o, n, 2); be(o, 0, 2);
    o.resize(44, 0);
    o.insert(o.end(), dir.begin(), dir.end());
    o.insert(o.end(), body.begin(), body.end());
    return o;
}

static float right(const canvas2d::TextRun &r) { float m = -1e9f; for (auto &g : r.glyphs) m = std::max(m, g.x1); return m; }
static float left(const canvas2d::TextRun &r) { float m = 1e9f; for (auto &g : r.glyphs) m = std::min(m, g.x0); return m; }

int main(int argc, char **argv) {
    assert(argc > 2);
    canvas2d::setBackend(nullptr);
    const std::string dir = std::string(argv[2]) + "/";
    const std::vector<uint8_t> ttf = font_file::read(argv[1]);
    assert(ttf.size() > 1000);
    const std::vector<uint8_t> woff = toWoff(ttf);
    put(dir + "a b.woff", woff);
    std::vector<uint8_t> cut(woff.begin(), woff.begin() + woff.size() / 2), text(4000, 'x');
    put(dir + "cut.woff", cut);
    put(dir + "text.ttf", text);

    // Every table survives the round trip; damaged and foreign files are refused.
    const std::vector<uint8_t> back = font_file::read(dir + "a b.woff");
    const uint32_t n = font_file::be16(&ttf[4]);
    assert(font_file::be16(&back[4]) == n);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *a = &ttf[12 + i * 16], *b = &back[12 + i * 16];
        const uint32_t size = font_file::be32(a + 12);
        assert(!memcmp(a, b, 8) && font_file::be32(b + 12) == size);
        assert(!memcmp(&ttf[font_file::be32(a + 8)], &back[font_file::be32(b + 8)], size));
    }
    assert(font_file::read(dir + "cut.woff").empty());
    assert(font_file::read(dir + "text.ttf").empty());
    assert(font_file::read(dir + "none.ttf").empty());

    const std::string css =
        "/* @font-face { font-family: Old; src: url(old.ttf); } */\n"
        "@font-face { font-family: 'GameFont'; src: url(\"x.eot\"); src: url('x.eot?#iefix') format('eot'), url('a%20b.woff'); }\n"
        "@FONT-FACE{src:url(text.ttf);font-family:Broken}\n"
        "@font-face { font-family: \"Second One\"; src: url('a b.woff'); }";
    auto faces = font_file::cssFaces(css);
    assert(faces.size() == 3 && faces[0].family == "GameFont" && faces[0].url == "a b.woff");
    assert(faces[1].family == "Broken" && faces[2].family == "Second One");
    put(dir + "gamefont.css", std::vector<uint8_t>(css.begin(), css.end()));
    assert(canvas2d::loadCssFonts(dir));
    assert(!canvas2d::isFontLoaded("Second One"));   // read when first used

    dom::Canvas c;
    c.width = 400; c.height = 60; c.pixels.resize(400 * 60, {0, 0, 0, 0});
    c.state.font = "28px 'second one', sans-serif";
    const float w = canvas2d::measureText(&c, "Hello there");
    assert(canvas2d::isFontLoaded("second one") && w > 50);
    c.state.font = "28px Broken, GameFont";
    assert(std::fabs(canvas2d::measureText(&c, "Hello there") - w) < 0.01f);

    // Text wider than maxWidth is squeezed into it, wherever it is anchored.
    canvas2d::TextRun full, tight, mid;
    c.state.textAlign = "left";
    assert(canvas2d::buildTextRun(&c, "Hello there", 10, 40, -1, false, full));
    assert(canvas2d::buildTextRun(&c, "Hello there", 10, 40, w / 2, false, tight));
    assert(std::fabs((right(tight) - 10) * 2 - (right(full) - 10)) < 0.1f);
    assert(std::fabs(left(tight) - 10) <= std::fabs(left(full) - 10) + 0.01f);
    assert(tight.glyphs[0].y0 == full.glyphs[0].y0);
    assert(canvas2d::buildTextRun(&c, "Hello there", 10, 40, w + 5, false, mid));
    assert(right(mid) == right(full));
    c.state.textAlign = "center";
    assert(canvas2d::buildTextRun(&c, "Hello there", 100, 40, w / 2, false, mid));
    assert(std::fabs(right(mid) - (100 + w / 4)) < 2.5f);
    puts("fonts OK");
    return 0;
}

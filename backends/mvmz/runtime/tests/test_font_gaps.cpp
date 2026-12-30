// Letters and spaces a font lacks: another font draws them, and what is drawn
// takes the room that was measured (#110). args: full font, digits-only font.
#include "canvas2d.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>

int main(int argc, char **argv) {
    assert(argc == 3);
    // A font without a space or letters (#110's Japanese font has no space):
    // letters come from another font, and a space keeps its width when drawn.
    canvas2d::loadFont("Digits", argv[2]);
    dom::Canvas c;
    c.width = 300; c.height = 60; c.pixels.resize(300 * 60);
    auto width = [&](const char *font, const char *s) { c.state.font = font; return canvas2d::measureText(&c, s); };
    auto lastLeft = [&](const char *font, const char *s) {
        c.state.font = font;
        canvas2d::TextRun run;
        assert(canvas2d::buildTextRun(&c, s, 0, 40, -1, false, run) && !run.glyphs.empty());
        return run.glyphs.back().x0;
    };
    assert(std::fabs(width("40px Digits", " ") - 10.f) < 0.01f);
    assert(std::fabs(lastLeft("40px Digits", "2 2") - lastLeft("40px Digits", "22") - 10.f) < 1.01f);
    canvas2d::loadFont("Plain", argv[1]);
    for (const char *s : {" ", "Wi", "20", "2 W"})
        assert(std::fabs(width("40px Digits", s) - width("40px Plain", s)) < 0.1f);
    assert(std::fabs(lastLeft("40px Digits", "2 W") - lastLeft("40px Plain", "2 W")) < 1.01f);
    puts("font gaps OK");
    return 0;
}

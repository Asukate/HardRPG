// Letters drawn into their sheet when a text first needs them give the pixels of
// a sheet drawn whole, and so do outlines made without the scratch sheet's edge. Usage: test font.ttf
#include "canvas2d.h"
#include "dom_shim.h"
#include <cstdio>
#include <cstring>
#include <string>

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    canvas2d::loadFont("Lazy", argv[1]);
    canvas2d::loadFont("Whole", argv[1]);
    const char *texts[] = {"Item", "Items 12/99", "Jagged, quick WAVE!", "~{|}@#", "caf\xc3\xa9 No. 7", " ", "0123456789 HP"};
    int bad = 0, inked = 0;
    for (int size : {12, 20, 26, 36, 40, 72, 130})
        for (int stroke = 0; stroke < 2; ++stroke)
            for (const char *text : texts) {
                dom::Canvas c[2];
                for (int k = 0; k < 2; ++k) {
                    canvas2d::setLazyGlyphs(k == 0);
                    canvas2d::setOutlineEdge(k == 0);
                    canvas2d::createCanvas(&c[k], 900, 200);
                    auto &s = c[k].state;
                    s.font = std::to_string(size) + (k ? "px Whole" : "px Lazy");
                    s.fillR = s.fillG = s.fillB = 255; s.fillA = 255;
                    s.lineWidth = 1 + size % 8;
                    if (stroke) canvas2d::strokeText(&c[k], text, 10.25f, 140.f, 0.f);
                    canvas2d::fillText(&c[k], text, 10.25f, 140.f, 0.f);
                    canvas2d::syncToCpu(&c[k]);
                }
                if (std::memcmp(c[0].pixels.data(), c[1].pixels.data(), c[0].pixels.size() * 4)) {
                    std::fprintf(stderr, "FAIL %d px '%s' stroke %d\n", size, text, stroke);
                    ++bad;
                }
                for (const auto &p : c[0].pixels) if (p.a) { ++inked; break; }
            }
    if (inked < 80) { std::fprintf(stderr, "FAIL only %d texts left ink\n", inked); ++bad; }
    if (!bad) std::printf("lazy glyphs ok\n");
    return bad != 0;
}

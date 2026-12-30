// source-in, destination-out/over/atop, and Pixi's sprite tint built on the last one.
#include "canvas2d.h"
#include "dom_shim.h"
#include <cstdio>
#include <cstdlib>

static int failures = 0;
static void is(const dom::RGBA &p, int r, int g, int b, int a, const char *what) {
    if (std::abs(p.r - r) <= 2 && std::abs(p.g - g) <= 2 && std::abs(p.b - b) <= 2 && std::abs(p.a - a) <= 2) return;
    std::fprintf(stderr, "FAIL %s: %d,%d,%d,%d, expected %d,%d,%d,%d\n", what, p.r, p.g, p.b, p.a, r, g, b, a);
    failures++;
}
static void image(dom::Canvas &c, dom::RGBA p) {   // premultiplied
    canvas2d::createCanvas(&c, 8, 8);
    for (auto &q : c.pixels) q = p;
}

int main() {
    // Half covered red over half covered blue.
    struct { dom::Gco op; int r, g, b, a; const char *what; } cases[] = {
        {dom::Gco::SOURCE_IN, 64, 0, 0, 64, "source-in"},
        {dom::Gco::DESTINATION_OUT, 0, 0, 64, 64, "destination-out"},
        {dom::Gco::DESTINATION_OVER, 64, 0, 128, 192, "destination-over"},
        {dom::Gco::DESTINATION_ATOP, 64, 0, 64, 128, "destination-atop"}};
    for (auto &t : cases) {
        dom::Canvas dst, src;
        image(dst, {0, 0, 128, 128});
        image(src, {128, 0, 0, 128});
        dst.state.gco = t.op;
        canvas2d::drawImage(&dst, &src, 0, 0, 8, 8, 0, 0, 8, 8);
        is(dst.pixels[27], t.r, t.g, t.b, t.a, t.what);
        image(dst, {0, 0, 128, 128});
        dst.state.gco = t.op;
        dst.state.fillR = 255; dst.state.fillG = dst.state.fillB = 0; dst.state.fillA = 128;
        canvas2d::fillRect(&dst, 0, 0, 8, 8);
        is(dst.pixels[27], t.r, t.g, t.b, t.a, t.what);
    }
    // PIXI.CanvasTinter.tintWithMultiply on a picture with empty, half and full pixels.
    dom::Canvas out, pic;
    canvas2d::createCanvas(&out, 8, 8);
    image(pic, {0, 0, 0, 0});
    pic.pixels[1] = {128, 128, 128, 128};
    pic.pixels[2] = {255, 255, 255, 255};
    out.state.fillR = 200; out.state.fillG = 100; out.state.fillB = 50; out.state.fillA = 255;
    canvas2d::fillRect(&out, 0, 0, 8, 8);
    out.state.gco = dom::Gco::MULTIPLY;
    canvas2d::drawImage(&out, &pic, 0, 0, 8, 8, 0, 0, 8, 8);
    out.state.gco = dom::Gco::DESTINATION_ATOP;
    canvas2d::drawImage(&out, &pic, 0, 0, 8, 8, 0, 0, 8, 8);
    is(out.pixels[0], 0, 0, 0, 0, "tint keeps empty pixels empty");
    is(out.pixels[1], 100, 50, 25, 128, "tint of a half covered pixel");
    is(out.pixels[2], 200, 100, 50, 255, "tint of a full pixel");
    if (!failures) std::puts("shape blends: ok");
    return failures != 0;
}

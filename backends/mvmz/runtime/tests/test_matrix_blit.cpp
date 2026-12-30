// Colours through a matrix: values, opacity, stretching, blending and clip.
#include "canvas2d.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

static int failures = 0;
static void check(bool ok, const char *what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL %s\n", what);
    failures++;
}
static bool near(const dom::RGBA &p, int r, int g, int b, int a) {
    return std::abs(p.r - r) < 2 && std::abs(p.g - g) < 2 && std::abs(p.b - b) < 2 && std::abs(p.a - a) < 2;
}

int main() {
    dom::Canvas src, dst;
    canvas2d::createCanvas(&src, 8, 4);
    canvas2d::createCanvas(&dst, 20, 10);
    for (auto &p : src.pixels) p = {100, 50, 0, 200};   // premultiplied: 127.5, 63.75, 0
    src.pixels[0] = {0, 0, 0, 0};
    // Red to green, green to blue doubled, red from a constant; half opacity.
    const float m[13] = {0, 0, 0, 0.2f, 1, 0, 0, 0, 0, 2, 0, 0, 0.5f};
    const float from[4] = {0, 0, 8, 4};
    const int to[4] = {2, 1, 16, 8};
    canvas2d::matrixBlit(&dst, &src, from, to, m);
    check(near(dst.pixels[5 * 20 + 10], 20, 50, 50, 100), "matrix on straight colours");
    check(near(dst.pixels[1 * 20 + 2], 0, 0, 0, 0) && dst.pixels[1 * 20 + 5].a > 50, "empty stays empty, stretched");
    check(near(dst.pixels[0], 0, 0, 0, 0) && near(dst.pixels[9 * 20 + 19], 0, 0, 0, 0), "only the target area");

    for (auto &p : dst.pixels) p = {0, 0, 0, 255};
    dst.state.gco = dom::Gco::LIGHTER;
    dst.state.clipping = true;
    dst.state.clipX = 4; dst.state.clipY = 0; dst.state.clipW = 4; dst.state.clipH = 10;
    canvas2d::matrixBlit(&dst, &src, from, to, m);
    check(near(dst.pixels[5 * 20 + 5], 20, 50, 50, 255), "added");
    check(near(dst.pixels[5 * 20 + 10], 0, 0, 0, 255), "clip");

    const auto before = dst.pixels;
    const float bad[13] = {NAN};
    canvas2d::matrixBlit(&dst, &src, from, to, bad);
    const float outside[4] = {4, 0, 8, 4};
    canvas2d::matrixBlit(&dst, &src, outside, to, m);
    check(before[105].r == dst.pixels[105].r, "bad values draw nothing");
    if (!failures) std::puts("matrix blit: OK");
    return failures != 0;
}

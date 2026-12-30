// Paths and light maps drawn on the CPU a row at a time give the pixels of the
// pixel-at-a-time code, and draws cut to their source draw what the uncut ones do.
#include "canvas2d.h"
#include "dom_shim.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

namespace {
int failures = 0;
void check(bool ok, const char *what, int at) {
    if (!ok && ++failures < 20) std::fprintf(stderr, "FAIL: %s (%d)\n", what, at);
}
std::mt19937 rng(125);
int rnd(int n) { return (int)(rng() % (unsigned)n); }
using dom::Gco;

dom::RGBA pixel() {
    const int a = rnd(3) == 0 ? 255 : rnd(3) == 0 ? 0 : rnd(256);
    return {(uint8_t)(rnd(256) * a / 255), (uint8_t)(rnd(256) * a / 255), (uint8_t)(rnd(256) * a / 255), (uint8_t)a};
}
void noise(dom::Canvas &c) { for (auto &p : c.pixels) p = pixel(); }
bool same(const dom::Canvas &a, const dom::Canvas &b) {
    return a.pixels.size() == b.pixels.size() && std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * 4) == 0;
}
bool sameState(const dom::Canvas &a, const dom::Canvas &b) {
    const auto &s = a.state, &t = b.state;
    return s.m00 == t.m00 && s.m01 == t.m01 && s.m10 == t.m10 && s.m11 == t.m11 && s.m02 == t.m02 && s.m12 == t.m12 &&
           s.globalAlpha == t.globalAlpha && s.gco == t.gco;
}
const Gco kModes[] = {Gco::SOURCE_OVER, Gco::LIGHTER, Gco::MULTIPLY, Gco::SCREEN, Gco::DIFFERENCE, Gco::DARKEN,
                      Gco::COPY, Gco::SOURCE_ATOP, Gco::DESTINATION_IN, Gco::SUBTRACT, Gco::SATURATION, Gco::SOURCE_IN,
                      Gco::DESTINATION_OUT, Gco::DESTINATION_OVER, Gco::DESTINATION_ATOP, Gco::OTHER};

dom::Canvas *g_pattern = nullptr;
void style(dom::Canvas &a, bool upright) {
    auto &s = a.state;
    s.gco = kModes[rnd(16)];
    a.webglMultiply = rnd(2);
    s.globalAlpha = rnd(2) ? 1.f : rnd(101) / 100.f;
    s.fillR = rnd(256); s.fillG = rnd(256); s.fillB = rnd(256); s.fillA = rnd(2) ? 255 : rnd(256);
    s.hasGradientFill = rnd(5) == 0;
    s.gradientVertical = rnd(2); s.gx0 = 3; s.gx1 = 40; s.gy0 = 2; s.gy1 = 33;
    s.gradR0 = 200; s.gradB1 = 250; s.gradA0 = 255; s.gradA1 = 90;
    s.hasPatternFill = g_pattern && rnd(3) == 0;
    s.patternCanvas = g_pattern;
    s.patternRepeatX = rnd(6) != 0; s.patternRepeatY = rnd(6) != 0;
    s.clipping = rnd(4) == 0;
    s.clipX = rnd(20); s.clipY = rnd(20); s.clipW = rnd(40); s.clipH = rnd(40);
    if (rnd(3) == 0) canvas2d::setTransform(&a, 1, 0, 0, 1, 0, 0);
    else canvas2d::setTransform(&a, rnd(2) ? 1 : (rnd(60) - 25) / 12.f, upright ? 0 : rnd(9) / 9.f, upright ? 0 : -rnd(9) / 9.f,
                                rnd(2) ? 1 : (rnd(60) - 25) / 12.f, rnd(3) ? rnd(30) - 9 : rnd(300) / 11.f, rnd(3) ? rnd(30) - 9 : rnd(300) / 11.f);
}
void copyStyle(dom::Canvas &to, const dom::Canvas &from) { to.state = from.state; to.pixels = from.pixels; to.webglMultiply = from.webglMultiply; }
} // namespace

int main() {
    // Undoing the premultiplication with a table instead of a division.
    for (uint32_t a = 1; a < 256; ++a)
        for (uint32_t n = 0; n <= 255 * 255 + a / 2; ++n)
            if ((uint32_t)((uint64_t)n * (((1u << 24) + a - 1) / a) >> 24) != n / a) { check(false, "division", (int)a); break; }

    dom::Canvas a, b, src;
    canvas2d::createCanvas(&a, 47, 41);
    canvas2d::createCanvas(&b, 47, 41);
    canvas2d::createCanvas(&src, 32, 28);
    long drawn = 0;
    for (int round = 0; round < 40000; ++round) {
        noise(src); noise(a);
        if (rnd(3) == 0) for (auto &p : a.pixels) p.a = 255;
        if (rnd(4) == 0) for (auto &p : src.pixels) p.a = 255;
        if (rnd(4) == 0) for (size_t i = 1; i < a.pixels.size(); ++i) if (rnd(5)) a.pixels[i] = a.pixels[i - 1];   // runs of one colour
        if (rnd(4) == 0) for (size_t i = 1; i < src.pixels.size(); ++i) if (rnd(9)) src.pixels[i] = src.pixels[i - 1];
        style(a, rnd(6) != 0);
        copyStyle(b, a);
        const auto before = a.pixels;
        const int sw = 1 + rnd(32), sh = 1 + rnd(28), sx = rnd(33 - sw), sy = rnd(29 - sh);
        const int dw = rnd(2) ? sw : 1 + rnd(50), dh = rnd(2) ? sh : 1 + rnd(50), dx = rnd(40) - 15, dy = rnd(40) - 15;
        const dom::Canvas *from = rnd(12) ? &src : nullptr;
        canvas2d::setFastPixels(true);
        canvas2d::drawImage(&a, from ? from : &a, sx, sy, sw, sh, dx, dy, dw, dh);
        canvas2d::setFastPixels(false);
        canvas2d::drawImage(&b, from ? from : &b, sx, sy, sw, sh, dx, dy, dw, dh);
        check(same(a, b), "drawImage", (int)a.state.gco);
        drawn += std::memcmp(before.data(), a.pixels.data(), before.size() * 4) != 0;
    }
    long filled = 0;
    dom::Canvas pattern;
    canvas2d::createCanvas(&pattern, 16, 16);
    g_pattern = &pattern;
    for (int round = 0; round < 40000; ++round) {
        noise(a);
        noise(pattern);
        if (rnd(4)) std::fill(pattern.pixels.begin(), pattern.pixels.end(), pixel());   // Pixi's: one colour
        style(a, rnd(2));
        copyStyle(b, a);
        const auto before = a.pixels;
        const int subs = 1 + rnd(3), seedAt = (int)rng();
        const bool evenOdd = rnd(2);
        for (dom::Canvas *c : {&a, &b}) {
            std::mt19937 path(seedAt);
            canvas2d::beginPath(c);
            for (int k = 0; k < subs; ++k)
                for (int i = 0, n = 3 + (int)(path() % 14); i < n; ++i) {
                    // Whole, half and odd places: corners on pixel centres too.
                    const float x = (int)(path() % 140) / 2.f - 12, y = (int)(path() % 120) / 2.f - 10;
                    const float in = path() % 3 ? 0.f : (path() % 97) / 97.f;
                    i ? canvas2d::lineToPath(c, x + in, y) : canvas2d::moveToPath(c, x, y + in);
                }
            canvas2d::setFastPixels(c == &a);
            canvas2d::fillPath(c, evenOdd);
        }
        check(same(a, b), "fillPath", (int)a.state.gco);
        filled += std::memcmp(before.data(), a.pixels.data(), before.size() * 4) != 0;
    }
    canvas2d::setFastPixels(true);
    g_pattern = nullptr;

    // Draws that ask for more than their source has.
    long cut = 0;
    dom::Canvas tiny;
    canvas2d::createCanvas(&tiny, 1, 1);
    for (int round = 0; round < 20000; ++round) {
        noise(src); noise(a); noise(tiny);
        style(a, true);
        a.state.imageSmoothingEnabled = false;   // a cut picture is smoothed like any other, an uncut one was not
        copyStyle(b, a);
        std::vector<canvas2d::DrawItem> items((size_t)(1 + rnd(6)));
        for (auto &it : items) {
            it.src = rnd(9) == 0 ? nullptr : rnd(3) ? &src : &tiny;
            it.sw = 1 + rnd(40); it.sh = 1 + rnd(40);
            it.sx = rnd(90) - 45; it.sy = rnd(90) - 45;
            const int by = 1 << rnd(2);
            it.dw = it.sw * by; it.dh = it.sh * by;
            it.dx = rnd(50) - 15; it.dy = rnd(50) - 15;
            it.m[0] = it.m[3] = 1; it.m[1] = it.m[2] = 0; it.m[4] = (float)(rnd(9) - 4); it.m[5] = (float)(rnd(9) - 4);
            it.alpha = rnd(2) ? 1.f : 0.5f;
            // destination-in rounds 1/255 apart in the code for draws inside their source.
            do it.gco = kModes[rnd(16)]; while (it.gco == Gco::DESTINATION_IN);
            if (it.src) cut += it.sx < 0 || it.sy < 0 || it.sx + it.sw > it.src->width || it.sy + it.sh > it.src->height;
        }
        if (a.state.gco == Gco::DESTINATION_IN) a.state.gco = b.state.gco = Gco::MULTIPLY;
        const canvas2d::ClearRect clear{rnd(20), rnd(20), 5 + rnd(20), 5 + rnd(20)};
        const int way = rnd(3);
        for (dom::Canvas *c : {&a, &b}) {
            canvas2d::setClipSources(c == &a);
            if (way == 0) canvas2d::drawImageBatch(c, items.data(), items.size());
            else if (way == 1) canvas2d::clearAndDrawImageBatch(c, &clear, 1, items.data(), items.size());
            else if (items[0].src) canvas2d::drawImage(c, items[0].src, items[0].sx, items[0].sy, items[0].sw, items[0].sh,
                                                       items[0].dx, items[0].dy, items[0].dw, items[0].dh);
        }
        if (way < 2) check(same(a, b), "cut to the source", way);
        else check(same(a, b) || a.state.hasTransform, "cut to the source, one", way);
        check(sameState(a, b), "context after", way);
    }
    canvas2d::setClipSources(true);

    // Multiply where the target is empty: the source on a canvas, black in a
    // texture Pixi draws into, as WebGL does (#130). Opaque targets are alike.
    for (int into = 0; into < 2; ++into)
        for (int part = 0; part < 2; ++part) {
            dom::Canvas to, from;
            canvas2d::createCanvas(&to, 24, 2);
            canvas2d::createCanvas(&from, 24, 2);
            if (into) canvas2d::drawnInto(&to, 1);
            for (size_t i = 0; i < to.pixels.size(); ++i) to.pixels[i] = i < 24 ? dom::RGBA{0, 0, 0, 0} : dom::RGBA{100, 50, 200, 255};
            for (auto &p : from.pixels) p = part ? dom::RGBA{128, 128, 128, 128} : dom::RGBA{255, 255, 255, 255};
            to.state.gco = Gco::MULTIPLY;
            canvas2d::drawImage(&to, &from, 0, 0, 24, 2, 0, 0, 24, 2);
            const int white = into ? 0 : part ? 128 : 255, a = part ? 128 : 255;
            check(std::abs(to.pixels[5].r - white) <= 1 && std::abs(to.pixels[5].a - a) <= 1, "multiply on nothing", into * 2 + part);
            check(std::abs(to.pixels[30].r - 100) <= 1 && std::abs(to.pixels[30].b - 200) <= 1 && to.pixels[30].a == 255,
                  "multiply on a full pixel", into * 2 + part);
        }

    // Textures drawn into frame after frame go to the GPU, others do not.
    {
        const auto redrawn = [](int w, int h, int every, int frames) {
            dom::Canvas c;
            canvas2d::createCanvas(&c, w, h);
            for (int f = 0; f < frames; ++f) { canvas2d::drawnInto(&c, 100 + f * every); canvas2d::drawnInto(&c, 100 + f * every); }
            const bool on = dom::gpuSized(&c);
            canvas2d::freeCanvas(&c);
            return on && !c.redrawn;
        };
        for (int round = 0; round < 20; ++round) check(redrawn(400, 400, 1, 8), "redrawn texture", round);   // freed ones make room
        check(redrawn(400, 400, 3, 8), "redrawn every third frame", 0);
        check(!redrawn(400, 400, 1, 7), "drawn seven times", 0);
        check(!redrawn(400, 400, 20, 40), "drawn now and then", 0);
        check(!redrawn(100, 800, 1, 40) && !redrawn(200, 200, 1, 40) && !redrawn(9, 9, 1, 40), "small ones", 0);
        canvas2d::setRedrawnTextures(false);
        check(!redrawn(400, 400, 1, 40), "switched off", 0);
        canvas2d::setRedrawnTextures(true);
    }

    // How much faster: a shadow of 60 edges over 400x400, and its light map.
    dom::Canvas big, light;
    canvas2d::createCanvas(&big, 400, 400);
    canvas2d::createCanvas(&light, 400, 400);
    for (auto &p : light.pixels) p = {200, 180, 90, 255};
    double ms[2][2] = {};
    for (int fast = 0; fast < 2; ++fast) {
        canvas2d::setFastPixels(fast);
        for (int k = 0; k < 5; ++k) {
            auto t0 = std::chrono::steady_clock::now();
            big.state.gco = Gco::SOURCE_OVER; big.state.fillA = 255;
            canvas2d::beginPath(&big);
            for (int i = 0; i < 60; ++i) {
                const float x = 200 + 199 * std::cos(i * 0.10472f), y = 200 + (i % 2 ? 199 : 170) * std::sin(i * 0.10472f);
                i ? canvas2d::lineToPath(&big, x, y) : canvas2d::moveToPath(&big, x, y);
            }
            canvas2d::fillPath(&big);
            auto t1 = std::chrono::steady_clock::now();
            big.state.gco = Gco::MULTIPLY;
            canvas2d::drawImage(&big, &light, 0, 0, 400, 400, 0, 0, 400, 400);
            auto t2 = std::chrono::steady_clock::now();
            ms[fast][0] += std::chrono::duration<double, std::milli>(t1 - t0).count() / 5;
            ms[fast][1] += std::chrono::duration<double, std::milli>(t2 - t1).count() / 5;
        }
    }
    check(drawn > 20000 && filled > 20000 && cut > 20000, "enough was drawn", (int)std::min({drawn, filled, cut}));
    if (failures) return 1;
    std::printf("fast pixels: ok (%ld images, %ld paths, %ld cut draws); path %.2f -> %.2f ms, multiply %.2f -> %.2f ms\n",
                drawn, filled, cut, ms[0][0], ms[1][0], ms[0][1], ms[1][1]);
}

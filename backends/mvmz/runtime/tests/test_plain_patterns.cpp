// fillRect with a small one-colour pattern must leave the same pixels as the
// general pattern code, and reach the backend as a plain fill or not at all.
#include "canvas2d.h"
#include "dom_shim.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
int failures = 0, calls = 0;
bool plainFill = false;
void check(bool ok, const char *what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    failures++;
}
struct Watch : canvas2d::Backend {
    const dom::Canvas *screen = nullptr;
    bool fillRect(dom::Canvas *c, int, int, int, int) override {
        if (c == screen) { calls++; plainFill = !c->state.hasPatternFill; }
        return false;
    }
} watch;

// Fills a painted canvas with the pattern; `oddPixel` makes it two-coloured.
void run(const char *name, dom::RGBA colour, bool oddPixel, float alpha, dom::Gco gco, bool clip,
         int wantCalls, bool wantPlain) {
    dom::Canvas screen, tile;
    canvas2d::createCanvas(&screen, 40, 30);
    canvas2d::createCanvas(&tile, 16, 16);
    for (size_t i = 0; i < screen.pixels.size(); i++) screen.pixels[i] = {uint8_t(i), 90, 30, 255};
    for (auto &p : tile.pixels) p = colour;
    if (oddPixel) tile.pixels[200] = {1, 2, 3, 255};
    auto &s = screen.state;
    s.fillR = 7; s.fillG = 8; s.fillB = 9; s.fillA = 200;
    s.hasPatternFill = true; s.patternCanvas = &tile;
    s.patternRepeatX = s.patternRepeatY = true;
    s.globalAlpha = alpha; s.gco = gco;
    if (clip) { s.clipping = true; s.clipX = 5; s.clipY = 6; s.clipW = 20; s.clipH = 10; }
    // What each covered pixel must become.
    auto want = screen.pixels;
    const float a = colour.a / 255.f * alpha;
    for (int y = 3; y < 28; y++) for (int x = 2; x < 38; x++) {
        if (clip && (x < 5 || x >= 25 || y < 6 || y >= 16)) continue;
        if (a == 1.f && gco == dom::Gco::SOURCE_OVER) want[y * 40 + x] = colour;
    }
    calls = 0; watch.screen = &screen;
    canvas2d::fillRect(&screen, 2, 3, 36, 25);
    check(calls == wantCalls, name);
    if (wantCalls) check(plainFill == wantPlain, name);
    if (!oddPixel && (a == 1.f || colour.a == 0))
        check(std::memcmp(want.data(), screen.pixels.data(), want.size() * 4) == 0, name);
    check(s.hasPatternFill && s.patternCanvas == &tile && !s.hasGradientFill && s.fillR == 7 &&
          s.fillG == 8 && s.fillB == 9 && s.fillA == 200, "the fill style is left as it was");
}
// A see-through pattern must land exactly like drawImage of the same picture.
void sameAsImage(const char *name, dom::Gco gco, float alpha, bool scaled) {
    dom::Canvas filled, drawn, tile;
    canvas2d::createCanvas(&filled, 40, 30);
    canvas2d::createCanvas(&drawn, 40, 30);
    canvas2d::createCanvas(&tile, 16, 16);
    for (size_t i = 0; i < tile.pixels.size(); i++) {
        const uint8_t a = uint8_t(i);
        tile.pixels[i] = {a, uint8_t(a / 2), uint8_t(a / 5), a};
    }
    for (dom::Canvas *c : {&filled, &drawn}) {
        for (size_t i = 0; i < c->pixels.size(); i++) c->pixels[i] = {uint8_t(i % 200), 90, 30, 255};
        c->state.gco = gco; c->state.imageSmoothingEnabled = false;
        c->state.globalAlpha = alpha;
        if (scaled) { c->state.hasTransform = true; c->state.m00 = c->state.m11 = 2.f; }
    }
    filled.state.hasPatternFill = true; filled.state.patternCanvas = &tile;
    filled.state.patternRepeatX = filled.state.patternRepeatY = true;
    canvas2d::fillRect(&filled, 0, 0, 16, 16);
    canvas2d::drawImage(&drawn, &tile, 0, 0, 16, 16, 0, 0, 16, 16);
    int worst = 0;
    for (int y = 0; y < 30; y++) for (int x = 0; x < 40; x++) {
        const auto &p = filled.pixels[y * 40 + x], &q = drawn.pixels[y * 40 + x];
        worst = std::max({worst, std::abs(p.r - q.r), std::abs(p.g - q.g), std::abs(p.b - q.b), std::abs(p.a - q.a)});
    }
    if (worst > 2) std::fprintf(stderr, "worst difference %d\n", worst);
    check(worst <= 2, name);
}
} // namespace

int main() {
    canvas2d::setBackend(&watch);
    const auto over = dom::Gco::SOURCE_OVER;
    run("empty pattern draws nothing", {0, 0, 0, 0}, false, 1.f, over, false, 0, false);
    run("black pattern is a plain fill", {0, 0, 0, 255}, false, 1.f, over, false, 1, true);
    run("coloured pattern in a clip", {10, 200, 30, 255}, false, 1.f, over, true, 1, true);
    run("faded pattern stays a pattern", {0, 0, 0, 255}, false, .5f, over, false, 1, false);
    run("see-through pattern stays a pattern", {0, 0, 0, 128}, false, 1.f, over, false, 1, false);
    run("two colours stay a pattern", {0, 0, 0, 255}, true, 1.f, over, false, 1, false);
    run("almost empty stays a pattern", {0, 0, 0, 0}, true, 1.f, over, false, 1, false);
    run("copy with an empty pattern stays", {0, 0, 0, 0}, true, 1.f, dom::Gco::COPY, false, 1, false);
    canvas2d::setBackend(nullptr);
    sameAsImage("see-through pattern", over, 1.f, false);
    sameAsImage("faded see-through pattern", over, .5f, false);
    sameAsImage("see-through additive pattern", dom::Gco::LIGHTER, 1.f, false);
    sameAsImage("scaled see-through pattern", over, 1.f, true);
    if (failures) return 1;
    std::puts("plain patterns: ok");
}

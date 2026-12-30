// A trimmed batch must leave the very pixels of the whole one: random images
// with empty and opaque areas, blends, positions and clips, drawn both ways.
#include "canvas2d.h"
#include "image_coverage.h"
#include <cstdio>
#include <cstring>
#include <random>

namespace {
int failures = 0;
std::mt19937 rng(7);
int rnd(int n) { return (int)(rng() % (unsigned)n); }
void check(bool ok, const char *what, int round) {
    if (ok) return;
    if (failures++ < 5) std::fprintf(stderr, "FAIL: %s (round %d)\n", what, round);
}

void paint(dom::Canvas &c, int w, int h, int kind) {   // 0 opaque, 1 patches, 2 empty, 3 noise
    canvas2d::createCanvas(&c, w, h);
    for (auto &p : c.pixels) {
        const uint8_t a = kind == 0 ? 255 : kind == 3 ? uint8_t(rnd(256)) : 0;
        p = {uint8_t(rnd(a + 1)), uint8_t(rnd(a + 1)), uint8_t(rnd(a + 1)), a};
    }
    for (int k = kind == 1 ? 1 + rnd(4) : 0; k > 0; --k) {
        const int x0 = rnd(w), y0 = rnd(h), x1 = std::min(w, x0 + 1 + rnd(200)), y1 = std::min(h, y0 + 1 + rnd(200));
        const uint8_t a = rnd(2) ? 255 : uint8_t(1 + rnd(255));
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x)
            c.pixels[(size_t)y * w + x] = {uint8_t(a / 2), uint8_t(a / 3), a, a};
    }
    canvas2d::measureCoverage(&c);
}
} // namespace

int main() {
    using dom::Gco;
    const Gco blends[] = {Gco::SOURCE_OVER, Gco::SOURCE_OVER, Gco::SOURCE_OVER, Gco::LIGHTER, Gco::MULTIPLY,
                          Gco::SCREEN, Gco::DESTINATION_IN};
    int trimmedRuns = 0, dropped = 0;
    for (int round = 0; round < 150; ++round) {
        dom::Canvas img[4], a, b;
        for (auto &i : img) paint(i, 300 + rnd(400), 260 + rnd(300), rnd(4));
        canvas2d::createCanvas(&a, 320, 240);
        for (auto &p : a.pixels) p = {uint8_t(rnd(256)), 40, 90, 255};
        canvas2d::createCanvas(&b, 320, 240);
        b.pixels = a.pixels;
        if (rnd(4) == 0) for (auto *c : {&a, &b}) {
            c->state.clipping = true; c->state.clipX = 20; c->state.clipY = 30; c->state.clipW = 200; c->state.clipH = 100;
        }
        std::vector<canvas2d::DrawItem> items(1 + rnd(6));
        for (auto &it : items) {
            it.src = &img[rnd(4)];
            const bool part = rnd(4) == 0;
            it.sx = part ? rnd(40) : 0; it.sy = part ? rnd(40) : 0;
            it.sw = it.dw = it.src->width - it.sx - (part ? rnd(9) : 0);
            it.sh = it.dh = it.src->height - it.sy - (part ? rnd(9) : 0);
            it.dx = rnd(3) - 1; it.dy = rnd(3) - 1;
            it.m[4] = (float)(rnd(2) ? 0 : rnd(500) - 350); it.m[5] = (float)(rnd(2) ? 0 : rnd(400) - 280);
            if (rnd(8) == 0) it.m[4] += .5f;
            if (rnd(10) == 0) it.m[0] = 1.25f;
            it.alpha = rnd(3) ? 1.f : .4f;
            it.gco = blends[rnd(7)];
        }
        std::vector<canvas2d::DrawItem> out;
        if (canvas2d::trimBatch(&a, items.data(), items.size(), false, out)) {
            ++trimmedRuns;
            dropped += out.size() < items.size();
        }
        canvas2d::setTrimDraws(true);
        canvas2d::drawImageBatch(&a, items.data(), items.size());
        canvas2d::setTrimDraws(false);
        canvas2d::drawImageBatch(&b, items.data(), items.size());
        check(std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * 4) == 0, "same pixels", round);
        check(a.state.m02 == b.state.m02 && a.state.m12 == b.state.m12 && a.state.m00 == b.state.m00 &&
              a.state.globalAlpha == b.state.globalAlpha && a.state.gco == b.state.gco, "same context after", round);
    }
    check(trimmedRuns > 60 && dropped > 10, "the rounds do trim", trimmedRuns);

    // An image changed after decoding is no longer trusted.
    dom::Canvas img, dst;
    paint(img, 300, 300, 2);
    canvas2d::createCanvas(&dst, 300, 300);
    canvas2d::DrawItem it;
    it.src = &img; it.sw = it.dw = it.sh = it.dh = 300;
    std::vector<canvas2d::DrawItem> out;
    check(canvas2d::trimBatch(&dst, &it, 1, false, out) && out.empty(), "an empty image is not drawn", 0);
    img.state.fillR = 9; img.state.fillA = 255;
    canvas2d::fillRect(&img, 3, 3, 5, 5);
    out.clear();
    check(!canvas2d::trimBatch(&dst, &it, 1, false, out), "a changed image is drawn whole", 0);
    if (failures) return 1;
    std::printf("image coverage: ok (%d of 150 batches trimmed)\n", trimmedRuns);
}

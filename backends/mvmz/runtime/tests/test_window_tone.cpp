// Window backgrounds: the tint, and the whole background drawn in one go, give the
// bytes of the pixel-at-a-time code. Run with "time" to compare the speed.
#include "canvas2d.h"
#include "dom_shim.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>

using dom::RGBA;
static std::mt19937 rng(816);
static int rnd(int n) { return (int)(rng() % (unsigned)n); }

static void size(dom::Canvas &c, int w, int h) {
    c.width = w; c.height = h; c.preferCpu = true; c.blank = false;
    c.pixels.assign((size_t)w * h, RGBA{0, 0, 0, 0});
}
// kind 0: every alpha, 1: opaque, 2: one alpha, 3: runs of clear pixels
static void noise(dom::Canvas &c, int kind) {
    int i = 0;
    for (auto &p : c.pixels) {
        int a = kind == 1 ? 255 : kind == 2 ? 192 : rnd(4) ? rnd(256) : 0;
        if (kind == 3 && (i / 11) % 2) a = 0;
        ++i;
        p = {(uint8_t)(rnd(256) * a / 255), (uint8_t)(rnd(256) * a / 255), (uint8_t)(rnd(256) * a / 255), (uint8_t)a};
    }
}
static bool same(const dom::Canvas &a, const dom::Canvas &b) {
    return std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * 4) == 0;
}
static double ms(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

int main(int argc, char **) {
    int bad = 0;
    const double tones[][3] = {{0, 0, 40}, {-34, 0, 68}, {255, -255, 1}, {300, -300, 0}, {12.5, -3.5, 7}, {-1, -1, -1}};
    for (int n = 0; n < 240; ++n) {
        dom::Canvas a, b;
        size(a, 1 + rnd(90), 1 + rnd(20)); noise(a, n % 4);
        size(b, a.width, a.height); b.pixels = a.pixels;
        const double *t = tones[(n / 4) % 6];
        canvas2d::setFastTone(true); canvas2d::adjustTone(&a, t[0], t[1], t[2]);
        canvas2d::setFastTone(false); canvas2d::adjustTone(&b, t[0], t[1], t[2]);
        if (!same(a, b)) { std::fprintf(stderr, "FAIL tone case %d\n", n); ++bad; }
    }
    // The whole background: gradient, pattern and tone, as Bitmap.blt and adjustTone draw them.
    for (int n = 0; n < 120; ++n) {
        dom::Canvas skin, a, b;
        size(skin, 192, 192); noise(skin, n % 4);
        const int w = 1 + rnd(400), h = 1 + rnd(400), q = n % 3 ? 95 : 96;
        size(a, w, h); size(b, w, h);
        a.pixels.clear(); a.blank = true;
        const double *t = tones[n % 6];
        canvas2d::setFastTone(true);
        if (n % 5 == 0) {   // something is drawn already: left alone
            a.pixels.assign((size_t)w * h, RGBA{1, 2, 3, 4}); a.blank = false;
            if (canvas2d::windowBack(&a, &skin, q, t[0], t[1], t[2]) || a.pixels[0].a != 4) {
                std::fprintf(stderr, "FAIL drew over a used canvas\n"); ++bad;
            }
            continue;
        }
        if (!canvas2d::windowBack(&a, &skin, q, t[0], t[1], t[2])) { std::fprintf(stderr, "FAIL refused %d\n", n); ++bad; continue; }
        canvas2d::setFastTone(false);
        canvas2d::drawImage(&b, &skin, 0, 0, q, q, 0, 0, w, h);
        for (int y = 0; y < h; y += 96) for (int x = 0; x < w; x += 96)
            canvas2d::drawImage(&b, &skin, 0, 96, std::min(96, w - x), std::min(96, h - y), x, y, std::min(96, w - x), std::min(96, h - y));
        canvas2d::adjustTone(&b, t[0], t[1], t[2]);
        if (!same(a, b)) { std::fprintf(stderr, "FAIL back case %d %dx%d\n", n, w, h); ++bad; }
    }
    if (argc > 1) for (int kind = 0; kind < 4; ++kind) {
        dom::Canvas c; size(c, 800, 436); noise(c, kind);
        double took[2];
        for (int on = 0; on < 2; ++on) {
            canvas2d::setFastTone(on);
            const auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < 8; ++i) canvas2d::adjustTone(&c, i % 2 ? 1 : -1, 0, 0);
            took[on] = ms(t) / 8;
        }
        std::printf("tone 800x436 kind %d: plain %.2f ms, fast %.2f ms\n", kind, took[0], took[1]);
    }
    if (!bad) std::printf("window tone ok\n");
    return bad != 0;
}

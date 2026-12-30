// A light mask repainted with the same fills is left alone; everything else
// must look exactly as if each fill had been done (canvas2d_repaint.inc).
#include "canvas2d.h"
#include "dom_shim.h"
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <vector>

struct Light { int x, y, r; uint8_t c[3]; };

// Drawing on another canvas ends a skipped repaint, so the copies are painted later.
static std::vector<std::function<void()>> g_later;
static void paintCopies() {
    for (auto &f : g_later) f();
    g_later.clear();
}

// The mask canvas and a copy that is painted without a memory of its fills.
struct Pair {
    dom::Canvas a, b;
    template <class F> void both(F f) { f(a); g_later.push_back([this, f] { b.repaint.reset(); f(b); }); }
};

static void solid(dom::Canvas &c, int x, int y, int w, int h, dom::Gco op, uint8_t r, uint8_t g, uint8_t b) {
    auto &s = c.state;
    s.hasGradientFill = false; s.gco = op; s.fillR = r; s.fillG = g; s.fillB = b; s.fillA = 255;
    canvas2d::fillRect(&c, x, y, w, h);
}
static void light(dom::Canvas &c, const Light &l) {
    auto &s = c.state;
    s.hasGradientFill = s.isRadial = true; s.gco = dom::Gco::LIGHTER;
    s.gx0 = s.gx1 = l.x; s.gy0 = s.gy1 = l.y; s.gradRadius0 = 0; s.gradRadius1 = l.r;
    s.gradientStops = {{0, {l.c[0], l.c[1], l.c[2], 255}}, {1, {0, 0, 0, 255}}};
    canvas2d::fillRect(&c, l.x - l.r, l.y - l.r, l.r * 2, l.r * 2);
}

int main() {
    std::mt19937 rng(7);
    auto pick = [&](int a, int b) { return a + (int)(rng() % (unsigned)(b - a + 1)); };
    int bad = 0, skipped = 0, painted = 0;
    auto check = [&](Pair &p, const char *what, int n) {   // reading settles, too
        std::vector<uint8_t> x((size_t)p.a.width * p.a.height * 4), y(x.size());
        canvas2d::getImageData(&p.a, 0, 0, p.a.width, p.a.height, x.data());
        paintCopies();
        p.b.repaint.reset();
        canvas2d::getImageData(&p.b, 0, 0, p.b.width, p.b.height, y.data());
        if (x != y && ++bad < 6) std::printf("frame %d: wrong after %s\n", n, what);
    };
    for (int run = 0; run < 40; run++) {
        Pair p, q;
        for (Pair *k : {&p, &q}) k->both([&](dom::Canvas &c) {
            canvas2d::createCanvas(&c, 60, 40);
            c.state.hasTransform = true; c.state.m00 = c.state.m11 = 0.5f;
        });
        std::vector<Light> lights;
        for (int i = pick(1, 5); i > 0; i--) lights.push_back({pick(-10, 130), pick(-10, 90), pick(5, 120), {(uint8_t)pick(0, 255), (uint8_t)pick(0, 255), (uint8_t)pick(0, 255)}});
        int tint = 0;
        for (int n = 0; n < 60; n++) {
            if (!pick(0, 4)) lights[(size_t)pick(0, (int)lights.size() - 1)].x += pick(-3, 3);
            if (!pick(0, 15) && lights.size() > 1) lights.pop_back();
            if (!pick(0, 15)) lights.push_back({pick(0, 120), pick(0, 80), 30, {90, 80, 70}});
            if (!pick(0, 12)) tint = pick(0, 60);
            const uint32_t before = p.a.version;
            const int stopAt = pick(0, 7) ? -1 : pick(0, (int)lights.size());
            p.both([&](dom::Canvas &c) { solid(c, 0, 0, 120, 80, dom::Gco::SOURCE_OVER, 0, 0, 0); });
            for (int i = 0; i < (int)lights.size(); i++) {
                if (i == stopAt) switch (pick(0, 4)) {     // something in the middle of a repaint
                    case 0: check(p, "a read halfway", n); break;
                    case 1: p.both([&](dom::Canvas &c) { canvas2d::clearRect(&c, 10, 10, 50, 30); }); break;
                    case 2: q.both([l = lights[0]](dom::Canvas &c) { solid(c, 0, 0, 120, 80, dom::Gco::SOURCE_OVER, 9, 9, 9); light(c, l); }); break;
                    case 3: q.both([&](dom::Canvas &c) { canvas2d::drawImage(&c, &c == &q.a ? &p.a : &p.b, 0, 0, 60, 40, 0, 0, 120, 80); }); break;
                    case 4: p.both([&](dom::Canvas &c) { canvas2d::resizeCanvas(&c, 60, 40); c.state.hasTransform = true; c.state.m00 = c.state.m11 = 0.5f; }); break;
                }
                p.both([l = lights[(size_t)i]](dom::Canvas &c) { light(c, l); });
            }
            if (pick(0, 9)) p.both([tint](dom::Canvas &c) { solid(c, 0, 0, 120, 80, dom::Gco::LIGHTER, tint, tint, tint); });
            (p.a.version == before ? skipped : painted)++;
            if (!pick(0, 9)) p.both([&](dom::Canvas &c) { solid(c, 3, 3, 9, 9, dom::Gco::SOURCE_OVER, 200, 0, 0); });
            if (!pick(0, 19)) p.both([&](dom::Canvas &c) { uint8_t px[16] = {1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255, 1, 1, 1, 255}; canvas2d::putImageData(&c, px, 4, 4, 2, 2); });
            if (pick(0, 3)) check(p, "a frame", n);
            check(q, "the other canvas", n);
        }
        paintCopies();
        canvas2d::freeCanvas(&p.a); canvas2d::freeCanvas(&q.a);
    }
    if (skipped < 100 || painted < 100) { std::printf("FAIL: %d repaints skipped, %d painted\n", skipped, painted); return 1; }
    std::printf("%s: %d repaints skipped, %d painted, %d wrong\n", bad ? "FAIL" : "ok", skipped, painted, bad);
    return bad ? 1 : 0;
}

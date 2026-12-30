// Radial gradient fills (canvas2d_radial.inc) must equal the per-pixel maths
// they replace, byte for byte: any transform, clip, alpha, blend mode or stops.
#include "canvas2d.h"
#include "dom_shim.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

using dom::RGBA;

static RGBA colourAt(const dom::CanvasStyle &s, int x, int y) {
    const float dx = x - s.gx0, dy = y - s.gy0;
    float t = (sqrtf(dx * dx + dy * dy) - s.gradRadius0) / (s.gradRadius1 - s.gradRadius0);
    t = std::max(0.f, std::min(1.f, t));
    const auto &st = s.gradientStops;
    if (st.size() == 1 || t <= st.front().offset) return st.front().color;
    if (t >= st.back().offset) return st.back().color;
    for (size_t i = 1; i < st.size(); i++) {
        if (t > st[i].offset) continue;
        const auto &l = st[i - 1], &r = st[i];
        const float span = r.offset - l.offset, k = span <= 1e-6f ? 1.f : (t - l.offset) / span;
        return {uint8_t(l.color.r + (r.color.r - l.color.r) * k), uint8_t(l.color.g + (r.color.g - l.color.g) * k),
                uint8_t(l.color.b + (r.color.b - l.color.b) * k), uint8_t(l.color.a + (r.color.a - l.color.a) * k)};
    }
    return st.back().color;
}

static void blend(RGBA &d, RGBA s, dom::Gco op) {
    const float sa = s.a / 255.f;
    if (op == dom::Gco::LIGHTER) {
        d.r = std::min(255.f, d.r + s.r * sa);
        d.g = std::min(255.f, d.g + s.g * sa);
        d.b = std::min(255.f, d.b + s.b * sa);
        d.a = std::min(255.f, d.a + (float)s.a);
    } else {
        d.r = s.r * sa + d.r * (1 - sa);
        d.g = s.g * sa + d.g * (1 - sa);
        d.b = s.b * sa + d.b * (1 - sa);
        d.a = s.a + d.a * (1 - sa);
    }
}

static void reference(dom::Canvas &c, int x, int y, int w, int h) {
    const auto &s = c.state;
    const float det = s.m00 * s.m11, i00 = s.m11 / det, i11 = s.m00 / det;
    for (int j = 0; j < c.height; j++)
        for (int i = 0; i < c.width; i++) {
            const float ux = i00 * (i - s.m02), uy = i11 * (j - s.m12);
            if (ux < x || uy < y || ux >= x + w || uy >= y + h) continue;
            if (s.clipping && (i < s.clipX || j < s.clipY || i >= s.clipX + s.clipW || j >= s.clipY + s.clipH)) continue;
            RGBA col = colourAt(s, (int)ux, (int)uy);
            col.a = uint8_t(col.a * s.globalAlpha);
            blend(c.pixels[(size_t)j * c.width + i], col, s.gco);
        }
}

int main() {
    std::mt19937 rng(72);
    auto pick = [&](int a, int b) { return a + (int)(rng() % (unsigned)(b - a + 1)); };
    int bad = 0;
    for (int n = 0; n < 3000; n++) {
        dom::Canvas a;
        a.width = pick(1, 120); a.height = pick(1, 90);
        a.pixels.resize((size_t)a.width * a.height);
        for (auto &p : a.pixels) { const int v = pick(0, 255); p = {(uint8_t)pick(0, v), (uint8_t)pick(0, v), (uint8_t)pick(0, v), (uint8_t)v}; }
        auto &s = a.state;
        s.hasGradientFill = s.isRadial = true;
        s.gco = pick(0, 3) ? dom::Gco::LIGHTER : dom::Gco::SOURCE_OVER;
        const float scales[] = {1.f, 0.5f, 0.25f, 2.f, 0.6f};
        if (pick(0, 3)) {
            s.hasTransform = true;
            s.m00 = scales[pick(0, 4)]; s.m11 = pick(0, 4) ? s.m00 : scales[pick(0, 4)];
            if (pick(0, 1)) { s.m02 = pick(-200, 200) / 8.f; s.m12 = pick(-200, 200) / 8.f; }
        }
        if (!pick(0, 3)) { s.clipping = true; s.clipX = pick(-10, 60) / 2.f; s.clipY = pick(-10, 60) / 2.f; s.clipW = pick(0, 80); s.clipH = pick(0, 80); }
        if (!pick(0, 3)) s.globalAlpha = pick(0, 255) / 255.f;
        s.gx0 = s.gx1 = pick(-400, 2000) / 8.f; s.gy0 = s.gy1 = pick(-400, 2000) / 8.f;
        s.gradRadius0 = pick(0, 2) ? 0 : pick(0, 20);
        const int r = (int)s.gradRadius0 + (pick(0, 3) ? pick(1, 200) : 800);
        s.gradRadius1 = r;
        const int stops = pick(1, 6);
        float off = 0;
        for (int k = 0; k < stops; k++) {
            const bool opaque = pick(0, 2) != 0;
            s.gradientStops.push_back({off, {(uint8_t)pick(0, 255), (uint8_t)pick(0, 255), (uint8_t)pick(0, 255), (uint8_t)(opaque ? 255 : pick(0, 255))}});
            off = std::min(1.f, off + pick(0, 50) / 100.f);
        }
        dom::Canvas b = a;
        const int x = (int)(s.gx0 - r), y = (int)(s.gy0 - r);
        for (int twice = 0; twice < 2; twice++) {
            canvas2d::fillRect(&a, x, y, r * 2, r * 2);
            reference(b, x, y, r * 2, r * 2);
        }
        if (std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * 4) != 0) {
            if (++bad < 6) std::printf("case %d differs: %dx%d r=%g..%g scale %g,%g stops %d alpha %g\n", n, a.width, a.height,
                                       s.gradRadius0, s.gradRadius1, s.m00, s.m11, stops, s.globalAlpha);
        }
    }
    // Additive solid fills share the same helper.
    for (int n = 0; n < 200; n++) {
        dom::Canvas a;
        a.width = pick(1, 23); a.height = 3; a.pixels.resize((size_t)a.width * 3);
        for (auto &p : a.pixels) p = {(uint8_t)pick(0, 255), (uint8_t)pick(0, 255), (uint8_t)pick(0, 255), (uint8_t)pick(0, 255)};
        a.state.gco = dom::Gco::LIGHTER;
        a.state.fillR = pick(0, 255); a.state.fillG = pick(0, 255); a.state.fillB = pick(0, 255); a.state.fillA = 255;
        dom::Canvas b = a;
        canvas2d::fillRect(&a, 1, 0, a.width, 2);
        for (int j = 0; j < 2; j++) for (int i = 1; i < b.width; i++) blend(b.pixels[(size_t)j * b.width + i], {a.state.fillR, a.state.fillG, a.state.fillB, 255}, dom::Gco::LIGHTER);
        if (std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * 4) != 0 && ++bad < 6) std::printf("solid case %d differs\n", n);
    }
    // The mask of #72: 456x312, one light of radius 800 at half size.
    dom::Canvas m;
    m.width = 456; m.height = 312; m.pixels.assign((size_t)456 * 312, RGBA{0, 0, 0, 255});
    auto &s = m.state;
    s.hasGradientFill = s.isRadial = s.hasTransform = true; s.m00 = s.m11 = 0.5f; s.gco = dom::Gco::LIGHTER;
    s.gx0 = s.gx1 = 440; s.gy0 = s.gy1 = 312; s.gradRadius1 = 800;
    s.gradientStops = {{0, {0xC5, 0xC2, 0xB5, 255}}, {1, {0, 0, 0, 255}}};
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; i++) canvas2d::fillRect(&m, -360, -488, 1600, 1600);
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; i++) reference(m, -360, -488, 1600, 1600);
    const auto t2 = std::chrono::steady_clock::now();
    const double fast = std::chrono::duration<double, std::milli>(t1 - t0).count() / 50, slow = std::chrono::duration<double, std::milli>(t2 - t1).count() / 50;
    std::printf("mask fill %.3f ms, per-pixel %.3f ms\n%s: %d bad\n", fast, slow, bad ? "FAIL" : "ok", bad);
    return bad ? 1 : 0;
}

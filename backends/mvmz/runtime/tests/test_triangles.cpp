// Textured triangles: no gap or double pixel on shared edges, transform, alpha,
// clip, cutting to a picture kept as several textures; and argument reading.
#include "canvas_args.h"
#include "triangle_clip.h"
#include <cmath>
#include <cstdio>
#include <limits>

static int failures = 0;
static void check(bool ok, const char *what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL %s\n", what);
    failures++;
}
static void picture(dom::Canvas &c, int w, int h, uint8_t a) {
    canvas2d::createCanvas(&c, w, h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
        c.pixels[(size_t)y * w + x] = {uint8_t(x * 3 * a / 255), uint8_t(y * 3 * a / 255), uint8_t(a / 2), a};
}
static double area(const std::vector<float> &t) {
    double s = 0;
    for (size_t i = 0; i < t.size(); i += 12)
        s += std::fabs((t[i + 4] - t[i]) * (t[i + 9] - t[i + 1]) - (t[i + 5] - t[i + 1]) * (t[i + 8] - t[i])) / 2;
    return s;
}

int main() {
    // A grid of half transparent triangles is the picture itself, pixel for pixel.
    dom::Canvas src, dst, want;
    picture(src, 60, 40, 128);
    canvas2d::createCanvas(&dst, 80, 60);
    canvas2d::createCanvas(&want, 80, 60);
    std::vector<float> mesh;
    for (int y = 0; y < 40; y += 10) for (int x = 0; x < 60; x += 12) {
        const float X0 = x, Y0 = y, X1 = x + 12, Y1 = y + 10;
        const float q[6][2] = {{X0, Y0}, {X1, Y0}, {X0, Y1}, {X0, Y1}, {X1, Y0}, {X1, Y1}};
        for (auto &p : q) mesh.insert(mesh.end(), {p[0], p[1], p[0], p[1]});
    }
    for (dom::Canvas *c : {&dst, &want}) { canvas2d::setTransform(c, 1, 0, 0, 1, 7, 5); c->state.globalAlpha = 0.5f; }
    check(canvas2d::drawTriangles(&dst, &src, mesh.data(), mesh.size() / 4), "drawn");
    canvas2d::drawImage(&want, &src, 0, 0, 60, 40, 0, 0, 60, 40);
    int off = 0;
    for (size_t i = 0; i < dst.pixels.size(); i++)
        if (std::abs(dst.pixels[i].a - want.pixels[i].a) > 2 || std::abs(dst.pixels[i].r - want.pixels[i].r) > 2 ||
            std::abs(dst.pixels[i].g - want.pixels[i].g) > 2) off++;
    check(off == 0, "same pixels as the whole picture");

    dom::Canvas clipped;
    canvas2d::createCanvas(&clipped, 80, 60);
    clipped.state.clipping = true;
    clipped.state.clipX = 10; clipped.state.clipY = 10; clipped.state.clipW = 5; clipped.state.clipH = 5;
    canvas2d::drawTriangles(&clipped, &src, mesh.data(), mesh.size() / 4);
    int painted = 0;
    for (auto &p : clipped.pixels) painted += p.a != 0;
    check(painted == 25, "clip");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float bad[12] = {0, 0, 0, 0, nan, 0, 10, 0, 0, 10, 0, 10};
    dom::Canvas untouched;
    canvas2d::createCanvas(&untouched, 80, 60);
    check(canvas2d::drawTriangles(&untouched, &src, bad, 3), "a triangle that is not finite is skipped");
    for (auto &p : untouched.pixels) check(p.a == 0, "nothing drawn for it");

    // The parts of a triangle in the picture's textures add up to the triangle.
    const float tri[12] = {3, 4, 100, 50, 210, 30, 1400, 200, 90, 170, 300, 1000};
    std::vector<float> all, parts;
    triangle_clip::append(tri, 0, 0, 1967, 1031, all);
    check(all.size() == 12, "uncut triangle stays one");
    for (int y = 0; y < 1031; y += 512) for (int x = 0; x < 1967; x += 512) {
        const float x1 = std::min(x + 512, 1967), y1 = std::min(y + 512, 1031);
        const size_t from = parts.size();
        triangle_clip::append(tri, x, y, x1, y1, parts);
        for (size_t i = from; i < parts.size(); i += 4)
            check(parts[i + 2] >= x && parts[i + 2] <= x1 && parts[i + 3] >= y && parts[i + 3] <= y1, "inside its texture");
    }
    check(std::fabs(area(parts) - area(all)) < 1.0, "parts cover the triangle once");

    using dom::Gco;
    check(canvas_args::gcoByName("destination-atop") == Gco::DESTINATION_ATOP &&
          canvas_args::gcoByName("source-over") == Gco::SOURCE_OVER &&
          canvas_args::gcoByName("darker") == Gco::DARKEN && canvas_args::gcoByName("hue") == Gco::OTHER, "blend names");
    double r[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 0, 0, 2, 30, 40, 0.25, 0};
    canvas2d::DrawItem one, two;
    canvas_args::batchPlacement(&dst, r, nullptr, one, nullptr);
    r[12] = INFINITY; r[14] = NAN;
    canvas_args::batchPlacement(&dst, r, &one, two, nullptr);
    check(two.m[0] == 2 && two.m[4] == 30 && two.m[5] == 40 && two.alpha == 0.25f, "previous placement stays");
    check(two.tint == 0xFFFFFF, "no tint");
    r[12] = 5; r[14] = 1; r[15] = 1 + (0xFFFFFF ^ 0x804020) * 16.0;
    canvas_args::batchPlacement(&dst, r, nullptr, two, nullptr);
    check(two.tint == 0x804020 && ((int)r[15] & 15) == 1, "tint and blend mode share a number");
    // A tinted item is the picture with its colours multiplied, alpha kept.
    dom::Canvas plain, tinted;
    canvas2d::createCanvas(&plain, 4, 4);
    canvas2d::createCanvas(&tinted, 4, 4);
    for (auto &p : plain.pixels) p = {200, 200, 200, 255};
    canvas2d::DrawItem item;
    item.src = &plain; item.sw = item.sh = item.dw = item.dh = 4; item.tint = 0x804020;
    canvas2d::drawImageBatch(&tinted, &item, 1);
    check(std::abs(tinted.pixels[5].r - 100) <= 1 && std::abs(tinted.pixels[5].g - 50) <= 1 &&
          std::abs(tinted.pixels[5].b - 25) <= 1 && tinted.pixels[5].a == 255 && plain.pixels[5].r == 200, "tinted item");
    if (!failures) std::puts("triangles: ok");
    return failures != 0;
}

// Additive neighbours put together by picture leave the very pixels of the
// draws in their own order, and the same context behind.
#include "additive_runs.h"
#include "canvas_args.h"
#include <cstdio>
#include <cstring>
#include <random>

namespace {
int failures = 0;
std::mt19937 rng(11);
int rnd(int n) { return (int)(rng() % (unsigned)n); }
void check(bool ok, const char *what, int round) {
    if (ok) return;
    if (failures++ < 5) std::fprintf(stderr, "FAIL: %s (round %d)\n", what, round);
}
int changes(const std::vector<canvas2d::DrawItem> &v) {
    int n = 0;
    for (size_t i = 1; i < v.size(); ++i) n += v[i].src != v[i - 1].src;
    return n;
}
} // namespace

int main() {
    using dom::Gco;
    int grouped = 0, before = 0, after = 0;
    for (int round = 0; round < 300; ++round) {
        dom::Canvas img[20], a, b;
        for (auto &i : img) {
            canvas2d::createCanvas(&i, 8 + rnd(20), 8 + rnd(20));
            for (auto &p : i.pixels) {
                const uint8_t al = uint8_t(rnd(256));
                p = {uint8_t(rnd(al + 1)), uint8_t(rnd(al + 1)), uint8_t(rnd(al + 1)), al};
            }
        }
        canvas2d::createCanvas(&a, 96, 64);
        for (auto &p : a.pixels) p = {uint8_t(rnd(200)), 40, 90, uint8_t(rnd(2) ? 255 : 200)};
        canvas2d::createCanvas(&b, 96, 64);
        b.pixels = a.pixels;
        const int pictures = round % 10 == 0 ? 20 : 2 + rnd(4), other = rnd(3) ? 25 : 4;
        std::vector<canvas2d::DrawItem> items(3 + rnd(60)), out;
        for (auto &it : items) {
            it.src = &img[rnd(pictures)];
            it.sw = it.dw = it.src->width; it.sh = it.dh = it.src->height;
            it.dx = -it.dw / 2; it.dy = -it.dh / 2;
            const float t = rnd(3) ? 0.f : (float)rnd(628) / 100.f, z = .5f + (float)rnd(20) / 10.f;
            it.m[0] = z * std::cos(t); it.m[1] = z * std::sin(t); it.m[2] = -it.m[1]; it.m[3] = it.m[0];
            it.m[4] = (float)rnd(960) / 10.f; it.m[5] = (float)rnd(640) / 10.f;
            it.alpha = (float)rnd(11) / 10.f;
            it.tint = rnd(2) ? 0xFFFFFFu : (uint32_t)rnd(0x1000000);
            it.gco = rnd(other) ? Gco::LIGHTER : rnd(2) ? Gco::SOURCE_OVER : Gco::MULTIPLY;
            if (rnd(40) == 0) it.src = nullptr;
        }
        if (canvas2d::groupAdditive(&a, items.data(), items.size(), out)) {
            ++grouped;
            before += changes(items); after += changes(out);
            check(out.size() == items.size(), "every draw is there", round);
            for (size_t i = 0; i < items.size() && i < out.size(); ++i)
                check((items[i].gco == Gco::LIGHTER && items[i].src) || (out[i].src == items[i].src && out[i].gco == items[i].gco &&
                       std::memcmp(out[i].m, items[i].m, sizeof(items[i].m)) == 0), "other draws keep their place", round);
        }
        canvas2d::setGroupAdditive(true);
        canvas2d::drawImageBatch(&a, items.data(), items.size());
        canvas2d::setGroupAdditive(false);
        canvas2d::drawImageBatch(&b, items.data(), items.size());
        check(std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * 4) == 0, "same pixels", round);
        check(a.state.m00 == b.state.m00 && a.state.m02 == b.state.m02 && a.state.m12 == b.state.m12 &&
              a.state.globalAlpha == b.state.globalAlpha && a.state.gco == b.state.gco, "same context after", round);
    }
    check(grouped > 150 && after * 3 < before * 2, "pictures are put together", after);

    // The record's last number: blend, inverted tint, and where the same picture was.
    double r[16] = {};
    r[8] = r[11] = 1; r[14] = 1;
    r[15] = 1 + (0xFFFFFF ^ 0x123456) * 16.0 + 4999 * 536870912.0;
    canvas2d::DrawItem it;
    dom::Canvas dst;
    canvas_args::batchPlacement(&dst, r, nullptr, it, nullptr);
    check(it.tint == 0x123456 && canvas_args::batchBlend(r) == 1 && canvas_args::batchSameAs(r, 5000) == 4999, "record", 0);
    check(canvas_args::batchSameAs(r, 100) == 0, "never before the first record", 0);
    // A smooth texture says nothing about where its picture is (#125: smooth
    // pictures were drawn with the image of the record before them).
    r[0] = 0; r[8] = r[11] = 2;
    for (const double back : {0.0, 1.0, 4999.0})
        for (const bool smooth : {false, true}) {
            r[15] = 2 + (0xFFFFFF ^ 0x123456) * 16.0 + (smooth ? 268435456.0 : 0) + back * 536870912.0;
            canvas_args::batchPlacement(&dst, r, nullptr, it, nullptr);
            check(canvas_args::batchSameAs(r, 5000) == (int32_t)back && it.smooth == smooth && it.tint == 0x123456 &&
                  canvas_args::batchBlend(r) == 2, "smooth and same-picture are apart", (int)back);
        }
    r[8] = r[11] = 1;
    r[15] = 3 + 0xFFFFFF * 16.0;
    check(canvas_args::batchSameAs(r, 5000) == 0 && canvas_args::batchBlend(r) == 3, "a record with its own picture", 0);
    // A smooth picture is still its own picture, resized or not.
    r[15] = 268435456.0;
    r[8] = 1.5;
    canvas_args::batchPlacement(&dst, r, nullptr, it, nullptr);
    check(canvas_args::batchSameAs(r, 5000) == 0 && it.smooth && it.tint == 0xFFFFFF && canvas_args::batchBlend(r) == 0, "a smooth picture is its own", 0);
    r[15] += 2 * 536870912.0;
    canvas_args::batchPlacement(&dst, r, nullptr, it, nullptr);
    check(canvas_args::batchSameAs(r, 5000) == 2 && it.smooth, "smooth and the same as another", 0);
    if (failures) return 1;
    std::printf("additive runs: ok (%d of 300 batches, picture changes %d -> %d)\n", grouped, before, after);
}

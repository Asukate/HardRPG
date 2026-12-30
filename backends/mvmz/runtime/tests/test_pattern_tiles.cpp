// Which repeating fills the graphics path takes, and the copies it draws.
#include "pattern_tiles.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
using pattern_tiles::cover;

int main() {
    // #70: a 64x48 floor on a 1280x720 screen, still and scrolled.
    CHECK(cover(0, 0, 1280, 720, 64, 48).count() == 300);
    CHECK(cover(-10, -7, 1280, 720, 64, 48).count() == 21 * 16);
    CHECK(cover(-10, -7, 1280, 720, 64, 48).drawable());
    CHECK(cover(5, 3, 1280, 720, 16, 16).drawable());
    CHECK(!cover(0, 0, 1280, 720, 3, 3).drawable());
    CHECK(!cover(0, 0, 0, 720, 64, 48).drawable());
    CHECK(!cover(0, 0, 1280, 720, 0, 48).drawable());

    // Every pixel is inside the copies, and no copy lies outside the fill.
    for (int x = -130; x <= 130; x += 13)
        for (int w : {1, 47, 48, 49, 500})
            for (int p : {1, 7, 48, 100}) {
                const auto r = cover(x, 0, w, 1, p, 1);
                CHECK(r.x0 * p <= x && (r.x0 + 1) * p > x);
                CHECK(r.x1 * p < x + w && (r.x1 + 1) * p >= x + w);
            }
    std::puts("pattern tiles: ok");
}

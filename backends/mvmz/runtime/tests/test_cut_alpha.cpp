// cutAlpha must leave the pixels of the getImageData / clear / putImageData loop it replaces.
#include "canvas2d.h"
#include "dom_shim.h"
#include <cstdio>
#include <cstring>
#include <vector>

int main() {
    int failures = 0;
    for (int cut : {0, 1, 128, 200, 220, 255, 256}) {
        // Every premultiplied (value, alpha) pair the canvas can hold.
        dom::Canvas a, b;
        canvas2d::createCanvas(&a, 256, 256);
        canvas2d::createCanvas(&b, 256, 256);
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++) {
                const uint8_t v = uint8_t(x < y ? x : y);
                a.pixels[y * 256 + x] = b.pixels[y * 256 + x] = {v, uint8_t(v / 2), uint8_t(y - v), uint8_t(y)};
            }
        std::vector<uint8_t> d(256 * 256 * 4);
        canvas2d::getImageData(&a, 0, 0, 256, 256, d.data());
        for (size_t i = 0; i < d.size(); i += 4)
            if (d[i + 3] < cut) d[i + 3] = 0;
        canvas2d::putImageData(&a, d.data(), 0, 0, 256, 256);
        canvas2d::cutAlpha(&b, cut);
        if (std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * sizeof(dom::RGBA))) {
            std::fprintf(stderr, "FAIL: cut %d differs\n", cut);
            failures++;
        }
    }
    if (!failures) std::puts("cut_alpha: ok");
    return failures ? 1 : 0;
}

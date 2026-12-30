// SVG pictures: recognised, sized in real units, shapes and transforms drawn.
#include "svg_image.h"
#include <cstdio>
#include <cstring>
#include <vector>

static int failures = 0;
static void check(bool ok, const char *what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL %s\n", what);
    failures++;
}
static std::vector<uint8_t> pixels;
static uint8_t *alloc(void *, int w, int h) { pixels.assign((size_t)w * h * 4, 0); return pixels.data(); }
static bool decode(const char *text, int &w, int &h) {
    return svg_image::decode((const uint8_t *)text, std::strlen(text), &w, &h, alloc, nullptr);
}
static bool is(const char *text) { return svg_image::isSvg((const uint8_t *)text, std::strlen(text)); }

int main() {
    const char *cursor = "<?xml version=\"1.0\"?>\n<!-- made by hand -->\n"
        "<svg width=\"48mm\" height=\"32mm\" viewBox=\"0 0 48 32\" xmlns=\"http://www.w3.org/2000/svg\">"
        "<g transform=\"matrix(1,0,0,1,4,0)\" style=\"fill:#ffffff\"><rect x=\"0\" y=\"8\" width=\"20\" height=\"16\"/>"
        "<path d=\"m 30,8 c 0,0 5,0 10,0 V 24 H 30 l 0,-16 z\" fill=\"#ff0000\"/></g></svg>";
    check(is(cursor) && is("\n <svg/>"), "recognised");
    check(!is("\x89PNG\r\n") && !is("<html></html>") && !is(""), "nothing else is");
    int w = 0, h = 0;
    check(decode(cursor, w, h), "drawn");
    check(w == 181 && h == 121, "millimetres at 96 dots per inch");
    const auto at = [&](double x, double y) { return pixels.data() + ((size_t)(y * h / 32) * w + (size_t)(x * w / 48)) * 4; };
    check(at(10, 16)[0] == 255 && at(10, 16)[1] == 255 && at(10, 16)[3] == 255, "moved rectangle");
    check(at(39, 16)[0] == 255 && at(39, 16)[1] == 0 && at(39, 16)[3] == 255, "path in its own colour");
    check(at(2, 16)[3] == 0 && at(28, 16)[3] == 0 && at(10, 4)[3] == 0, "empty around them");
    check(!decode("<svg xmlns=\"http://www.w3.org/2000/svg\"></svg>", w, h), "no size, no picture");
    check(!decode("<svg width=\"99999\" height=\"9\"></svg>", w, h), "too large");
    if (!failures) std::puts("svg image: OK");
    return failures != 0;
}

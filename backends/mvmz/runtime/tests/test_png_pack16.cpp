// A PNG decoded in strips straight to 16-bit (src/png_pack16.h) gives the same
// format, bytes and coverage as the whole 32-bit picture packed afterwards.
#include "../src/hue_rotate.h"
#include "../src/png_pack16.h"
#include <cstdio>
#include <cstdlib>
#include <zlib.h>

static void chunk(std::vector<uint8_t> &png, const char *type, const std::vector<uint8_t> &d) {
    auto be = [&](uint32_t v) { for (int i = 3; i >= 0; --i) png.push_back((uint8_t)(v >> (8 * i))); };
    be((uint32_t)d.size()); const size_t at = png.size();
    png.insert(png.end(), type, type + 4); png.insert(png.end(), d.begin(), d.end());
    be((uint32_t)crc32(0, png.data() + at, (uInt)(d.size() + 4)));
}

// alpha: 0 opaque, 1 holes in one late row only, 2 also half clear pixels.
static std::vector<uint8_t> makePng(int w, int h, int alpha) {
    std::vector<uint8_t> raw;
    unsigned seed = 7u * w + h + alpha;
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        for (int x = 0; x < w; ++x) {
            seed = seed * 1103515245u + 12345u;
            uint8_t a = 255;
            if (alpha && y == h - 2 && (x & 3)) a = 0;
            if (alpha == 2 && y > h / 2 && (x % 5) == 0) a = (uint8_t)(seed >> 24);
            raw.insert(raw.end(), {(uint8_t)(seed >> 8), (uint8_t)(x + y), (uint8_t)(seed >> 16), a});
        }
    }
    uLongf n = compressBound(raw.size());
    std::vector<uint8_t> z(n), png = {137, 80, 78, 71, 13, 10, 26, 10};
    compress(z.data(), &n, raw.data(), raw.size());
    z.resize(n);
    auto b = [](int v, int s) { return (uint8_t)(v >> s); };
    chunk(png, "IHDR", {b(w, 24), b(w, 16), b(w, 8), b(w, 0), b(h, 24), b(h, 16), b(h, 8), b(h, 0), 8, 6, 0, 0, 0});
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});
    return png;
}

static std::vector<uint8_t> g_whole;
static uint8_t *alloc(void *, int w, int h) { g_whole.assign((size_t)w * h * 4, 0); return g_whole.data(); }

int main() {
    int fails = 0;
    const int sizes[][2] = {{960, 880}, {333, 401}, {64, 64}, {1000, 65}};
    for (const auto &sz : sizes) for (int alpha = 0; alpha < 3; ++alpha) for (double hue : {0.0, 40.0}) {
        const int w = sz[0], h = sz[1];
        std::vector<uint8_t> png = makePng(w, h, alpha);
        SharedBytes bytes{std::vector<uint8_t>(png)};
        if (hue != 0.0) bytes = hue_rotate::tag(bytes, hue);
        int gw = 0, gh = 0;
        bool ok = host::decodeImageInto(bytes.data(), bytes.size(), &gw, &gh, alloc, nullptr) == 1 && gw == w && gh == h;
        const uint8_t fmt = tex16::premultiplyAndClassify(g_whole.data(), (size_t)w * h);
        canvas2d::ImageCoverage want(w, h);
        want.addRows(reinterpret_cast<const dom::RGBA *>(g_whole.data()), 0, h);
        std::vector<uint8_t> packed((size_t)w * h * 2);
        tex16::pack(g_whole.data(), packed.data(), w, h, 0, fmt);

        png_pack16::Bytes out;
        uint8_t got = 0;
        auto coverage = std::make_shared<canvas2d::ImageCoverage>(w, h);
        ok = ok && png_pack16::decode(bytes.data(), bytes.size(), w, h, out, got, &coverage) &&
             got == fmt && fmt == alpha + 1 && out.size() == packed.size() && std::equal(packed.begin(), packed.end(), out.data()) && coverage->cells == want.cells;
        if (!ok) { ++fails; std::printf("FAIL %dx%d alpha=%d hue=%.0f fmt=%d/%d\n", w, h, alpha, hue, got, fmt); }
    }
    // A damaged file fails and leaves nothing behind.
    std::vector<uint8_t> cut = makePng(333, 401, 2);
    png_pack16::Bytes out;
    uint8_t fmt = 0;
    cut.resize(cut.size() / 2);
    if (png_pack16::decode(cut.data(), cut.size(), 333, 401, out, fmt, nullptr) || !out.empty()) { ++fails; std::puts("FAIL cut file"); }
    // Memory refused: says so, does not end the program.
    if (out.alloc((size_t)-1 / 4) || !out.empty()) { ++fails; std::puts("FAIL refused block"); }
    std::printf("png pack16: %d failures\n", fails);
    return fails != 0;
}

// Pictures stored without their blank borders look the same (tile_boxes.h), and
// come back from their compressed copy (tile_backup.h).
// Extra PNG files on the command line are checked too and their sizes printed.
#include "tile_boxes.h"
#include "tile_backup.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>
#include <functional>
#include <png.h>
#include <random>
#include <string>

using namespace canvas2d;
using Px = std::vector<dom::RGBA>;
struct Pic { int w, h, cols; std::vector<PrepackedTile> tiles; int seenW = 0, seenH = 0; };
static size_t g_refuseFrom = SIZE_MAX;
static bool canAlloc(size_t n) { return n < g_refuseFrom; }

static Pic build(const Px &px, int w, int h, int tile, int strip, bool trim) {
    TileBander b;
    assert(b.start(w, h, tile, canAlloc, trim));
    Pic p{w, h, b.cols, {}};
    p.tiles.resize((size_t)b.cols * b.rows);
    for (int y = 0; y < h;) {
        const int n = std::min({strip, h - y, tile - y % tile});
        assert(b.add(y, n, px.data() + (size_t)y * w, [&](int ty, std::vector<PrepackedTile> &t) {
            std::move(t.begin(), t.end(), p.tiles.begin() + (size_t)ty * t.size());
            return true;
        }));
        y += n;
    }
    assert(b.complete());
    return p;
}

// Rectangles on pixel centres, as the GPU draws them; texel reads clamp.
struct Target {
    int w, h;
    std::vector<float> c;      // 4 per pixel
    std::vector<int> hits;
};
static void texel(const PrepackedTile &t, int x, int y, float out[4]) {
    x = std::clamp(x, 0, t.box.w - 1);
    y = std::clamp(y, 0, t.box.h - 1);
    uint16_t v;
    std::memcpy(&v, t.packed16.data() + ((size_t)y * t.box.w + x) * 2, 2);
    uint8_t p[4];
    tex16::unpack(v, t.texFmt, p);
    for (int k = 0; k < 4; ++k) out[k] = p[k];
}
static void quad(Target &to, const PrepackedTile *t, bool linear, double x0, double y0, double x1, double y1,
                 double u0, double v0, double u1, double v1) {
    for (int y = std::max(0, (int)std::floor(y0) - 1); y < std::min(to.h, (int)std::ceil(y1) + 1); ++y)
        for (int x = std::max(0, (int)std::floor(x0) - 1); x < std::min(to.w, (int)std::ceil(x1) + 1); ++x) {
            const double cx = x + 0.5, cy = y + 0.5;
            if (cx < x0 || cx >= x1 || cy < y0 || cy >= y1) continue;
            float out[4] = {0, 0, 0, 0};
            if (t) {
                const double u = (u0 + (u1 - u0) * (cx - x0) / (x1 - x0)) * t->box.w;
                const double v = (v0 + (v1 - v0) * (cy - y0) / (y1 - y0)) * t->box.h;
                if (!linear) texel(*t, (int)std::floor(u), (int)std::floor(v), out);
                else {
                    const double fu = u - 0.5, fv = v - 0.5;
                    const int iu = (int)std::floor(fu), iv = (int)std::floor(fv);
                    const float a = (float)(fu - iu), b = (float)(fv - iv);
                    float s[4][4];
                    texel(*t, iu, iv, s[0]); texel(*t, iu + 1, iv, s[1]);
                    texel(*t, iu, iv + 1, s[2]); texel(*t, iu + 1, iv + 1, s[3]);
                    for (int k = 0; k < 4; ++k)
                        out[k] = (s[0][k] * (1 - a) + s[1][k] * a) * (1 - b) + (s[2][k] * (1 - a) + s[3][k] * a) * b;
                }
            }
            const size_t i = (size_t)y * to.w + x;
            ++to.hits[i];
            for (int k = 0; k < 4; ++k) to.c[i * 4 + k] = out[k];
        }
}
// The loop of the backend's draws (drawTiled, drawRun, tintBlit).
static Target draw(const Pic &p, int tile, int sx, int sy, int sw, int sh, double dx, double dy, double dw, double dh,
                   int W, int H, bool blanks, bool linear) {
    Target to{W, H, std::vector<float>((size_t)W * H * 4), std::vector<int>((size_t)W * H)};
    const float first = 1.f / 16.f;
    const TileGrid g{p.seenW ? p.seenW : p.w, p.seenH ? p.seenH : p.h, p.w, p.h, p.cols, (int)p.tiles.size() / p.cols, tile};
    assert(tileQuads(g, sx, sy, sw, sh, (float)dx, (float)dy, (float)dw, (float)dh, first, 0.f, blanks,
        [&](size_t i, int tw, int th) {
            assert(tw == p.tiles[i].tw && th == p.tiles[i].th);
            return p.tiles[i].box;
        },
        [&](size_t i, bool blank, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) {
            assert(blank || p.tiles[i].box.w > 0);
            quad(to, blank ? nullptr : &p.tiles[i], linear, x0, y0, x1, y1, u0, v0, u1, v1);
        }));
    return to;
}

static size_t g_pixels = 0, g_different = 0;
static void compare(const Target &a, const Target &b, bool coverage, float tolerance) {
    for (size_t i = 0; i < a.hits.size(); ++i) {
        if (coverage) assert((a.hits[i] > 0) == (b.hits[i] > 0) && b.hits[i] <= 1);
        ++g_pixels;
        for (int k = 0; k < 4; ++k)
            if (std::fabs(a.c[i * 4 + k] - b.c[i * 4 + k]) > tolerance) { ++g_different; break; }
    }
}

static void same(const Px &px, int w, int h, int tile, std::mt19937 &r, int draws) {
    const Pic whole = build(px, w, h, tile, 64, false), cut = build(px, w, h, tile, 1 + r() % 64, true);
    // Every pixel is there, with the same bits.
    uint64_t held = 0;
    for (size_t i = 0; i < whole.tiles.size(); ++i) {
        const auto &a = whole.tiles[i], &b = cut.tiles[i];
        assert(a.tw == b.tw && a.th == b.th && a.texFmt == b.texFmt && a.box.w == a.tw && a.box.h == a.th);
        assert(b.box.x >= 0 && b.box.x + b.box.w <= b.tw && b.box.y >= 0 && b.box.y + b.box.h <= b.th && b.box.x % 8 == 0);
        assert(b.packed16.size() == (size_t)b.box.w * b.box.h * 2);
        held += b.packed16.size();
        for (int y = 0; y < a.th; ++y)
            for (int x = 0; x < a.tw; ++x) {
                uint16_t va, vb = 0;
                std::memcpy(&va, &a.packed16[((size_t)y * a.tw + x) * 2], 2);
                const int bx = x - b.box.x, by = y - b.box.y;
                if (bx >= 0 && bx < b.box.w && by >= 0 && by < b.box.h)
                    std::memcpy(&vb, &b.packed16[((size_t)by * b.box.w + bx) * 2], 2);
                assert(va == vb);
            }
        // The blank rectangles and the stored one make up the tile.
        TileBox rest[4];
        int area = b.box.w * b.box.h;
        if (area != b.tw * b.th)
            for (int k = blankRects(b.box, b.tw, b.th, rest); k-- > 0;) area += rest[k].w * rest[k].h;
        assert(area == b.tw * b.th);
    }
    assert(held == tileBytes(cut.tiles) && held <= tileBytes(whole.tiles));
    // Through the compressed copy and back.
    std::vector<PrepackedTile> back;
    const SharedBytes zip = tile_backup::pack(cut.tiles, canAlloc);
    if (!zip.empty()) {
        assert(tile_backup::unpack(zip, back, canAlloc) && back.size() == cut.tiles.size());
        for (size_t i = 0; i < back.size(); ++i)
            assert(back[i].packed16 == cut.tiles[i].packed16 && back[i].texFmt == cut.tiles[i].texFmt &&
                   back[i].box.x == cut.tiles[i].box.x && back[i].box.y == cut.tiles[i].box.y &&
                   back[i].box.w == cut.tiles[i].box.w && back[i].tw == cut.tiles[i].tw);
    }
    for (int d = 0; d < draws; ++d) {
        int sx = 0, sy = 0, sw = w, sh = h;
        if (d % 3) { sx = r() % w; sy = r() % h; sw = 1 + r() % (w - sx); sh = 1 + r() % (h - sy); }
        const double scale = d % 4 == 0 ? 1.0 : 0.3 + (r() % 1000) / 600.0;
        const double dx = d % 2 ? (int)(r() % 40) - 20 : (r() % 4000) / 100.0 - 20, dy = (int)(r() % 40) - 20;
        const int W = 300, H = 200;
        for (const bool blanks : {false, true})
            for (const bool linear : {false, true}) {
                const Target a = draw(whole, tile, sx, sy, sw, sh, dx, dy, sw * scale, sh * scale, W, H, blanks, linear);
                const Target b = draw(cut, tile, sx, sy, sw, sh, dx, dy, sw * scale, sh * scale, W, H, blanks, linear);
                compare(a, b, blanks, linear ? 0.01f : 0.f);
            }
    }
}

static bool readPng(const char *path, Px &px, int &w, int &h) {
    png_image im = {};
    im.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&im, path)) return false;
    im.format = PNG_FORMAT_RGBA;
    w = im.width; h = im.height;
    px.resize((size_t)w * h);
    if (!png_image_finish_read(&im, nullptr, px.data(), 0, nullptr)) return false;
    tex16::premultiplyAndClassify(reinterpret_cast<uint8_t *>(px.data()), px.size());
    return true;
}

// A picture stored smaller than the game sees it: in tiles it covers what one
// texture would, and shows the same within the smoothing at the cuts.
static void scaledPictures() {
    std::mt19937 r(11);
    for (int round = 0; round < 40; ++round) {
        const int seenW = 100 + r() % 200, seenH = 80 + r() % 150;
        const int w = std::max(1, seenW * (int)(50 + r() % 50) / 100), h = std::max(1, seenH * w / seenW);
        Px px((size_t)w * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) px[(size_t)y * w + x] = {(uint8_t)(x * 200 / w), (uint8_t)(y * 200 / h), 90, 255};
        Pic one = build(px, w, h, 512, 64, false), cut = build(px, w, h, 64, 64, true);
        one.seenW = cut.seenW = seenW;
        one.seenH = cut.seenH = seenH;
        for (int d = 0; d < 12; ++d) {
            int sx = 0, sy = 0, sw = seenW, sh = seenH;
            if (d % 3) { sx = r() % seenW; sy = r() % seenH; sw = 1 + r() % (seenW - sx); sh = 1 + r() % (seenH - sy); }
            const double scale = d % 4 ? 0.3 + (r() % 1000) / 600.0 : 1.0;
            const int dx = (int)(r() % 40) - 20, dy = (int)(r() % 40) - 20;
            const Target a = draw(one, 512, sx, sy, sw, sh, dx, dy, sw * scale, sh * scale, 300, 200, false, true);
            const Target b = draw(cut, 64, sx, sy, sw, sh, dx, dy, sw * scale, sh * scale, 300, 200, false, true);
            for (size_t i = 0; i < a.hits.size(); ++i) {
                assert((a.hits[i] > 0) == (b.hits[i] > 0) && b.hits[i] <= 1);
                for (int k = 0; k < 4; ++k) assert(std::fabs(a.c[i * 4 + k] - b.c[i * 4 + k]) < 14.f);
            }
        }
    }
}

int main(int argc, char **argv) {
    scaledPictures();
    std::mt19937 r(7);
    for (int round = 0; round < 60; ++round) {
        const int tile = round % 2 ? 64 : 32, w = 1 + r() % 230, h = 1 + r() % 150;
        Px px((size_t)w * h, dom::RGBA{0, 0, 0, 0});
        const int shapes = round % 7 == 0 ? 0 : 1 + r() % 3;
        for (int s = 0; s < shapes; ++s) {
            const int x0 = r() % w, y0 = r() % h, bw = 1 + r() % 60, bh = 1 + r() % 60, kind = r() % 3;
            for (int y = y0; y < std::min(h, y0 + bh); ++y)
                for (int x = x0; x < std::min(w, x0 + bw); ++x) {
                    const uint8_t a = kind == 0 ? 255 : kind == 1 ? (r() & 1 ? 255 : 0) : (uint8_t)r();
                    px[(size_t)y * w + x] = {(uint8_t)(r() % (a + 1)), (uint8_t)(r() % (a + 1)), (uint8_t)(r() % (a + 1)), a};
                }
        }
        same(px, w, h, tile, r, 12);
    }
    // The dither pattern depends on the place in the picture, also in the copy.
    assert(g_pixels > 1000000);
    std::printf("tile boxes: %zu of %zu drawn pixels differ\n", g_different, g_pixels);
    assert(g_different == 0);

    // Triangle draws: the whole picture as one tile box has nothing left over.
    const TileBox none{0, 0, 0, 0};
    TileBox rest[4];
    assert(blankRects(none, 40, 30, rest) == 1 && rest[0].w == 40 && rest[0].h == 30);

    // No memory: refused, never aborted; nothing leaks into the total.
    {
        Px px(512 * 512, dom::RGBA{9, 9, 9, 255});
        TileBander b;
        g_refuseFrom = 1000;
        assert(!b.start(512, 512, 512, canAlloc));
        g_refuseFrom = SIZE_MAX;
        Pic p = build(px, 512, 512, 512, 64, true);
        g_refuseFrom = 1000;
        assert(tile_backup::pack(p.tiles, canAlloc).empty());
        g_refuseFrom = SIZE_MAX;
        SharedBytes z = tile_backup::pack(p.tiles, canAlloc);
        assert(!z.empty() && tile_backup::g_total.load() == z.size());
        std::vector<PrepackedTile> out;
        std::vector<uint8_t> cutOff(z.data(), z.data() + z.size() / 2);
        assert(!tile_backup::unpack(SharedBytes(std::move(cutOff)), out));
        assert(!tile_backup::unpack(SharedBytes(), out));
        z.clear();
        assert(tile_backup::g_total.load() == 0);
    }

    uint64_t full = 0, held = 0, zip = 0;
    for (int i = 1; i < argc; ++i) {
        Px px;
        int w, h;
        if (!readPng(argv[i], px, w, h)) { std::printf("skip %s\n", argv[i]); continue; }
        const Pic p = build(px, w, h, 512, 64, true);
        full += (uint64_t)w * h * 2;
        held += tileBytes(p.tiles);
        zip += tile_backup::pack(p.tiles).size();
        g_pixels = g_different = 0;
        same(px, w, h, 512, r, 6);
        if (g_different) std::printf("DIFFERS %zu of %zu: %s\n", g_different, g_pixels, argv[i]);
        assert(!g_different);
    }
    if (argc > 1)
        std::printf("%d pictures: %.1f MB whole, %.1f MB stored, copies %.2f MB\n", argc - 1, full / 1048576.0,
                    held / 1048576.0, zip / 1048576.0);
    std::puts("tile boxes: ok");
}

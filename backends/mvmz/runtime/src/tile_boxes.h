#pragma once
// Pictures kept in graphics memory without their blank borders.
//
// Many games draw a figure from full-screen layers (body, hair, one arm):
// each picture is as big as the screen and nearly all of it is empty.
// Karryn's Prison: 94 of 100 pixels, 2.3 MB a layer, two dozen layers a pose.
// Every tile of a big picture is stored only as large as the rectangle that
// holds something, and not at all when it is blank. The drawing below leaves
// out the rest, which gives the same pixels: a stored rectangle keeps one
// blank pixel around its contents, so smoothing at its edge reads what it
// would have read in the whole picture.
#include "canvas2d.h"
#include "dom_shim.h"
#include "tex16.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace canvas2d {

// The used part of a rectangle of premultiplied pixels, found row by row.
class TileExtent {
    int x0 = 0, x1 = -1, y0 = 0, y1 = -1;   // both ends included
public:
    void addRow(const dom::RGBA *px, int n, int y) {
        const auto word = [px](int x) { uint32_t v; std::memcpy(&v, px + x, 4); return v; };
        int l = 0;
        for (; l + 4 <= n; l += 4)
            if (word(l) | word(l + 1) | word(l + 2) | word(l + 3)) break;
        while (l < n && !word(l)) ++l;
        if (l == n) return;
        int r = n - 1;
        const int stop = x1 < x0 ? l : std::max(l, x1);   // only what widens it matters
        while (r > stop && !word(r)) --r;
        if (x1 < x0) { x0 = l; x1 = r; y0 = y; }
        else { x0 = std::min(x0, l); x1 = std::max(x1, r); }
        y1 = y;
    }
    // What to store of a tw x th tile. The left edge is a multiple of 8, where
    // the dither pattern repeats and texture rows have no padding.
    TileBox box(int tw, int th) const {
        if (x1 < x0) return {0, 0, 0, 0};
        TileBox b;
        b.x = std::max(0, x0 - 1) & ~7;
        b.y = std::max(0, y0 - 1);
        b.w = std::min(tw, (x1 + 2 + 7) & ~7) - b.x;
        b.h = std::min(th, y1 + 2) - b.y;
        if ((int64_t)b.w * b.h * 8 > (int64_t)tw * th * 7) return {0, 0, tw, th};
        return b;
    }
};

// One stored tile from 32-bit pixels: `px` is the tile's first pixel, `stride`
// the pixels from row to row, `y0` the tile's row in the picture (dither).
inline bool packTile(const dom::RGBA *px, size_t stride, int tw, int th, int y0, uint8_t fmt,
                     const TileBox &box, bool (*canAlloc)(size_t), PrepackedTile &out) {
    out.tw = tw;
    out.th = th;
    out.box = box;
    out.texFmt = fmt;
    std::vector<uint8_t>().swap(out.packed16);
    const size_t bytes = (size_t)box.w * box.h * 2u;
    if (!bytes) return true;
    if (canAlloc && !canAlloc(bytes)) return false;
    out.packed16.resize(bytes);
    for (int r = 0; r < box.h; ++r)
        tex16::pack(reinterpret_cast<const uint8_t *>(px + (size_t)(box.y + r) * stride + box.x),
                    out.packed16.data() + (size_t)r * box.w * 2u, box.w, 1, y0 + box.y + r, fmt);
    return true;
}

// Rows of a decoding picture in, finished rows of tiles out.
class TileBander {
    int w = 0, h = 0, tile = 0, bandY = 0;
    std::vector<dom::RGBA> band;
    std::vector<uint8_t> fmt;
    std::vector<TileExtent> extents;
    std::vector<PrepackedTile> done;
    bool (*ask)(size_t) = nullptr;
    bool trim = true;

public:
    int cols = 0, rows = 0;

    bool start(int width, int height, int tileSize, bool (*canAlloc)(size_t), bool trimBlank = true) {
        trim = trimBlank;
        w = width; h = height; tile = tileSize; ask = canAlloc; bandY = 0;
        if (w <= 0 || h <= 0 || tile <= 0) return false;
        cols = (w + tile - 1) / tile;
        rows = (h + tile - 1) / tile;
        const size_t px = (size_t)w * std::min(tile, h);
        if (ask && !ask(px * sizeof(dom::RGBA))) return false;
        band.resize(px);
        reset();
        return true;
    }
    // `px`: premultiplied rows, never across two rows of tiles. `finished` gets
    // (row of tiles, its tiles) and may take the tiles; false stops.
    template <class Finished>
    bool add(int y, int n, const dom::RGBA *px, Finished &&finished) {
        if (n <= 0 || y < bandY || y + n > h || y - bandY + n > tile) return false;
        for (int tx = 0; tx < cols; ++tx) {
            const int x0 = tx * tile, tw = std::min(tile, w - x0);
            for (int r = 0; r < n; ++r) {
                const dom::RGBA *row = px + (size_t)r * w + x0;
                extents[tx].addRow(row, tw, y - bandY + r);
                if (fmt[tx] != tex16::k4444)
                    fmt[tx] = std::max(fmt[tx], tex16::classify(
                        reinterpret_cast<const uint8_t *>(row), (size_t)tw));
            }
        }
        std::memcpy(band.data() + (size_t)(y - bandY) * w, px, (size_t)w * n * sizeof(dom::RGBA));
        const int end = y + n;
        if (end != h && end - bandY != tile) return true;
        const int th = end - bandY;
        done.resize((size_t)cols);
        for (int tx = 0; tx < cols; ++tx) {
            const int x0 = tx * tile, tw = std::min(tile, w - x0);
            if (!packTile(band.data() + x0, (size_t)w, tw, th, bandY, fmt[tx],
                          trim ? extents[tx].box(tw, th) : TileBox{0, 0, tw, th}, ask, done[tx]))
                return false;
        }
        if (!finished(bandY / tile, done)) return false;
        bandY = end;
        reset();
        return true;
    }
    bool complete() const { return h > 0 && bandY == h; }

private:
    void reset() {
        fmt.assign((size_t)cols, tex16::k565);
        extents.assign((size_t)cols, TileExtent());
    }
};

// Graphics memory of these tiles, in bytes.
inline uint64_t tileBytes(const std::vector<PrepackedTile> &tiles) {
    uint64_t n = 0;
    for (const auto &t : tiles) n += t.packed16.size();
    return n;
}

// Where along a drawn edge the stored part begins and ends. The edge reads the
// tile from `a` to `b` (pixels); lo..hi is stored, and reaches past an end
// that is the tile's own.
struct TileCut {
    float t0 = 0.f, t1 = 1.f, s0, s1;
    TileCut(float a, float b, int lo, int size, int full) : s0(a), s1(b) {
        const int hi = lo + size;
        if (lo > 0 && a < (float)lo) {
            t0 = b > a ? std::min(1.f, ((float)lo - a) / (b - a)) : 1.f;
            s0 = (float)lo;
        }
        if (hi < full && b > (float)hi) {
            t1 = b > a ? std::max(0.f, ((float)hi - a) / (b - a)) : 0.f;
            s1 = (float)hi;
        }
    }
    bool empty() const { return t1 <= t0; }
};

// Splits one drawn tile into its stored part and, with `blanks`, the blank
// rest (blend modes where a transparent source changes the target).
// emit(blank, x0, y0, x1, y1, u0, v0, u1, v1)
template <class Emit>
void tileParts(const TileBox &box, int tw, int th, float x0, float y0, float x1, float y1,
               float a0, float b0, float a1, float b1, bool blanks, Emit &&emit) {
    if (box.w == tw && box.h == th) {
        emit(false, x0, y0, x1, y1, a0 / tw, b0 / th, a1 / tw, b1 / th);
        return;
    }
    const TileCut cx(a0, a1, box.x, box.w, tw), cy(b0, b1, box.y, box.h, th);
    if (box.w <= 0 || box.h <= 0 || cx.empty() || cy.empty()) {
        if (blanks) emit(true, x0, y0, x1, y1, 0.f, 0.f, 1.f, 1.f);
        return;
    }
    const float mx0 = cx.t0 > 0.f ? x0 + (x1 - x0) * cx.t0 : x0;
    const float mx1 = cx.t1 < 1.f ? x0 + (x1 - x0) * cx.t1 : x1;
    const float my0 = cy.t0 > 0.f ? y0 + (y1 - y0) * cy.t0 : y0;
    const float my1 = cy.t1 < 1.f ? y0 + (y1 - y0) * cy.t1 : y1;
    if (blanks) {
        if (cy.t0 > 0.f) emit(true, x0, y0, x1, my0, 0.f, 0.f, 1.f, 1.f);
        if (cy.t1 < 1.f) emit(true, x0, my1, x1, y1, 0.f, 0.f, 1.f, 1.f);
        if (cx.t0 > 0.f) emit(true, x0, my0, mx0, my1, 0.f, 0.f, 1.f, 1.f);
        if (cx.t1 < 1.f) emit(true, mx1, my0, x1, my1, 0.f, 0.f, 1.f, 1.f);
    }
    emit(false, mx0, my0, mx1, my1, (cx.s0 - box.x) / box.w, (cy.s0 - box.y) / box.h,
         (cx.s1 - box.x) / box.w, (cy.s1 - box.y) / box.h);
}

// Draws a rectangle of a picture kept in tiles. The tiles count stored pixels:
// a picture stored smaller than the game sees it (width x height) has fewer.
struct TileGrid {
    int width, height;      // as the game sees it
    int stored_w, stored_h; // as it is stored
    int cols, rows, tile;
    bool scaled() const { return stored_w != width || stored_h != height; }
    int tileW(int tx) const { return std::min(tile, stored_w - tx * tile); }
    int tileH(int ty) const { return std::min(tile, stored_h - ty * tile); }
};
// box(i, tw, th) -> TileBox; emit(i, blank, x0, y0, x1, y1, u0, v0, u1, v1).
// `first`, `last`: how far inside its edges a rectangle reads (stored pixels).
template <class Box, class Emit>
bool tileQuads(const TileGrid &g, int sx, int sy, int sw, int sh, float dx, float dy, float dw, float dh,
               float first, float last, bool blanks, Box &&box, Emit &&emit) {
    if (sx < 0 || sy < 0 || sw <= 0 || sh <= 0 || g.cols <= 0) return false;
    const float fx = (float)g.stored_w / g.width, fy = (float)g.stored_h / g.height;
    const float a0 = sx * fx, a1 = std::min((float)g.stored_w, (sx + sw) * fx);
    const float b0 = sy * fy, b1 = std::min((float)g.stored_h, (sy + sh) * fy);
    const int tx0 = (int)a0 / g.tile, tx1 = ((int)std::ceil(a1) - 1) / g.tile;
    const int ty0 = (int)b0 / g.tile, ty1 = ((int)std::ceil(b1) - 1) / g.tile;
    if (tx1 >= g.cols || ty1 >= g.rows) return false;
    const float kx = dw / (float)sw, ky = dh / (float)sh;
    // Same expression for a shared edge on both sides: no seams.
    const auto X = [&](float a) { return a <= a0 ? dx : a >= a1 ? dx + dw : dx + (a / fx - (float)sx) * kx; };
    const auto Y = [&](float b) { return b <= b0 ? dy : b >= b1 ? dy + dh : dy + (b / fy - (float)sy) * ky; };
    for (int ty = ty0; ty <= ty1; ++ty) {
        const int oy = ty * g.tile, th = g.tileH(ty);
        const float iy0 = std::max(b0, (float)oy), iy1 = std::min(b1, (float)(oy + th));
        if (iy0 >= iy1) continue;
        for (int tx = tx0; tx <= tx1; ++tx) {
            const int ox = tx * g.tile, tw = g.tileW(tx);
            const float ix0 = std::max(a0, (float)ox), ix1 = std::min(a1, (float)(ox + tw));
            if (ix0 >= ix1) continue;
            float s0 = ix0 - ox + first, s1 = ix1 - ox - last, t0 = iy0 - oy + first, t1 = iy1 - oy - last;
            if (s1 < s0) s0 = s1 = (s0 + s1) / 2.f;   // a sliver of a scaled picture
            if (t1 < t0) t0 = t1 = (t0 + t1) / 2.f;
            const size_t i = (size_t)ty * g.cols + tx;
            tileParts(box(i, tw, th), tw, th, X(ix0), Y(iy0), X(ix1), Y(iy1), s0, t0, s1, t1, blanks,
                      [&](bool blank, float x0, float y0, float x1, float y1,
                          float u0, float v0, float u1, float v1) {
                          emit(i, blank, x0, y0, x1, y1, u0, v0, u1, v1);
                      });
        }
    }
    return true;
}

// The rectangles of a tile outside its stored part (at most four).
inline int blankRects(const TileBox &b, int tw, int th, TileBox out[4]) {
    if (b.w <= 0 || b.h <= 0) { out[0] = {0, 0, tw, th}; return 1; }
    int n = 0;
    if (b.y > 0) out[n++] = {0, 0, tw, b.y};
    if (b.y + b.h < th) out[n++] = {0, b.y + b.h, tw, th - b.y - b.h};
    if (b.x > 0) out[n++] = {0, b.y, b.x, b.h};
    if (b.x + b.w < tw) out[n++] = {b.x + b.w, b.y, tw - b.x - b.w, b.h};
    return n;
}

} // namespace canvas2d

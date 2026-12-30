#pragma once
// Which parts of a decoded image hold anything, by 64x64 cell.
//
// Parallax-mapped games stack map-sized pictures: light and shadow layers
// that are mostly transparent, each drawn over the whole screen every frame,
// and base pictures that hide whatever was drawn below them. Knowing the
// empty and the opaque cells, a batch leaves out both. The pixels that are
// drawn, and their order, stay the same.
#include "canvas2d.h"
#include "dom_shim.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace canvas2d {

struct ImageCoverage {
    static constexpr int kCell = 64;
    static constexpr int kMinPixels = 65536;
    enum : uint8_t { Used = 1, Hole = 2 };   // some alpha > 0, some alpha < 255
    int w = 0, h = 0, cols = 0, rows = 0;
    std::vector<uint8_t> cells;

    ImageCoverage(int width, int height)
        : w(width), h(height), cols((width + kCell - 1) / kCell),
          rows((height + kCell - 1) / kCell), cells((size_t)cols * rows, 0) {}

    void addRows(const dom::RGBA *px, int y, int n) {
        for (int r = 0; r < n; ++r, px += w) {
            uint8_t *cell = &cells[(size_t)((y + r) / kCell) * cols];
            for (int c = 0; c < cols; ++c) {
                if (cell[c] == (Used | Hole)) continue;
                const int x1 = std::min(w, (c + 1) * kCell);
                uint8_t any = 0, all = 255;
                for (int x = c * kCell; x < x1; ++x) { any |= px[x].a; all &= px[x].a; }
                cell[c] |= (any ? Used : 0) | (all != 255 ? Hole : 0);
            }
        }
    }
    bool used(int c, int r) const { return cells[(size_t)r * cols + c] & Used; }
    bool opaque(int c, int r) const { return cells[(size_t)r * cols + c] == Used; }
};

// Remembers the coverage of a freshly decoded image (null: too small).
inline std::shared_ptr<ImageCoverage> newCoverage(int w, int h) {
    if ((int64_t)w * h < ImageCoverage::kMinPixels) return nullptr;
    return std::make_shared<ImageCoverage>(w, h);
}
inline void setCoverage(dom::Canvas *c, std::shared_ptr<const ImageCoverage> cov) {
    c->coverage = std::move(cov);
    c->coverageVersion = c->version;
}
inline void measureCoverage(dom::Canvas *c) {
    auto cov = newCoverage(c->width, c->height);
    if (!cov || c->pixels.size() < (size_t)c->width * c->height) return;
    cov->addRows(c->pixels.data(), 0, c->height);
    setCoverage(c, std::move(cov));
}

// Blends where a transparent source leaves the destination as it is.
inline bool emptyDrawsNothing(dom::Gco g) {
    return g == dom::Gco::SOURCE_OVER || g == dom::Gco::LIGHTER || g == dom::Gco::MULTIPLY ||
           g == dom::Gco::SCREEN;
}

// Rewrites a batch into `out` without the draws that cannot change a pixel.
// False: nothing to leave out, use the batch as it is. `anyOffset`: the
// renderer shares a pixel between two touching quads exactly (the GPU does);
// otherwise only draws at whole-pixel positions are cut up.
inline bool trimBatch(const dom::Canvas *dst, const DrawItem *items, size_t n, bool anyOffset,
                      std::vector<DrawItem> &out) {
    bool changed = false;
    const dom::Canvas *plain = nullptr;   // last source without coverage
    for (size_t i = 0; i < n; ++i) {
        const DrawItem &it = items[i];
        const dom::Canvas *src = it.src;
        const ImageCoverage *cov = nullptr;
        if (src && src != plain) {
            cov = src->coverage.get();
            if (!cov || src->coverageVersion != src->version || cov->w != src->width ||
                cov->h != src->height || src == dst) { cov = nullptr; plain = src; }
        }
        const bool fits = cov && it.m[0] == 1.f && it.m[1] == 0.f && it.m[2] == 0.f && it.m[3] == 1.f &&
            it.sw == it.dw && it.sh == it.dh && it.sx >= 0 && it.sy >= 0 && it.sw > 0 && it.sh > 0 &&
            it.sx + it.sw <= src->width && it.sy + it.sh <= src->height &&
            (int64_t)it.sw * it.sh >= ImageCoverage::kMinPixels && emptyDrawsNothing(it.gco);
        if (!fits) { if (changed) out.push_back(it); continue; }

        // The part of the source that lands on the canvas.
        const float x = it.dx + it.m[4], y = it.dy + it.m[5];
        const int left = (int)std::floor(std::max(0.f, -x)), top = (int)std::floor(std::max(0.f, -y));
        const int right = (int)std::ceil(std::min((float)it.sw, dst->width - x));
        const int bottom = (int)std::ceil(std::min((float)it.sh, dst->height - y));
        constexpr int K = ImageCoverage::kCell;
        const int sx0 = it.sx + left, sy0 = it.sy + top, sx1 = it.sx + right, sy1 = it.sy + bottom;
        if (sx0 >= sx1 || sy0 >= sy1) { if (changed) out.push_back(it); continue; }
        const int c0 = sx0 / K, c1 = (sx1 - 1) / K, r0 = sy0 / K, r1 = (sy1 - 1) / K;

        // Opaque over the whole canvas: nothing drawn before it will be seen.
        bool hides = it.gco == dom::Gco::SOURCE_OVER && it.alpha >= 1.f && !dst->state.clipping &&
                     x <= 0.f && y <= 0.f && x + it.sw >= dst->width && y + it.sh >= dst->height;
        for (int r = r0; r <= r1 && hides; ++r)
            for (int c = c0; c <= c1 && hides; ++c) hides = cov->opaque(c, r);
        if (hides) {
            if (i > 0) { out.clear(); changed = true; }
            if (changed) out.push_back(it);
            continue;
        }

        // A tiled fog repeats one source; the backend caches such runs whole.
        const bool tiledFog = it.gco == dom::Gco::LIGHTER &&
            ((i > 0 && items[i - 1].src == src) || (i + 1 < n && items[i + 1].src == src));
        const bool wholePixel = it.m[4] == std::floor(it.m[4]) && it.m[5] == std::floor(it.m[5]);
        if (tiledFog || (!anyOffset && !wholePixel)) { if (changed) out.push_back(it); continue; }

        // The used cells as rectangles: runs in a row, rows with equal runs joined.
        struct Rect { int c0, c1, r0, r1; };
        static constexpr size_t kMaxRects = 24;
        Rect rects[kMaxRects + 1];
        size_t count = 0, prev = 0;   // [prev, count): the row above's runs
        int64_t area = 0;
        for (int r = r0; r <= r1 && count <= kMaxRects; ++r) {
            const size_t begin = count;
            const int h = std::min(sy1, (r + 1) * K) - std::max(sy0, r * K);
            for (int c = c0; c <= c1 && count <= kMaxRects; ++c) {
                if (!cov->used(c, r)) continue;
                const int from = c;
                while (c < c1 && cov->used(c + 1, r)) ++c;
                rects[count++] = {from, c, r, r};
                area += (int64_t)h * (std::min(sx1, (c + 1) * K) - std::max(sx0, from * K));
            }
            bool same = begin > prev && count - begin == begin - prev;
            for (size_t k = 0; same && k < begin - prev; ++k)
                same = rects[prev + k].c0 == rects[begin + k].c0 && rects[prev + k].c1 == rects[begin + k].c1;
            if (same) {
                for (size_t k = prev; k < begin; ++k) rects[k].r1 = r;
                count = begin;
            } else {
                prev = begin;
            }
        }
        const int64_t visible = (int64_t)(sx1 - sx0) * (sy1 - sy0);
        if (count > kMaxRects || area * 100 > visible * 85) { if (changed) out.push_back(it); continue; }
        if (!changed) { out.assign(items, items + i); changed = true; }
        for (size_t k = 0; k < count; ++k) {
            DrawItem part = it;
            part.sx = std::max(sx0, rects[k].c0 * K);
            part.sy = std::max(sy0, rects[k].r0 * K);
            part.sw = part.dw = std::min(sx1, (rects[k].c1 + 1) * K) - part.sx;
            part.sh = part.dh = std::min(sy1, (rects[k].r1 + 1) * K) - part.sy;
            part.dx = it.dx + (part.sx - it.sx);
            part.dy = it.dy + (part.sy - it.sy);
            out.push_back(part);
        }
    }
    return changed;
}

} // namespace canvas2d

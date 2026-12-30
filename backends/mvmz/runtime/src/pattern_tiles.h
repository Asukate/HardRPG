#pragma once
#include <cmath>
#include <cstdint>

// How a repeating picture fills a rectangle when the graphics chip cannot
// repeat it itself (sides that are not powers of two): one quad per copy, all
// in the same draw. Shared by the queueing side and the render side of the
// Vita canvas, so that both take the same fills.
namespace pattern_tiles {

// 16x16 copies over a 1280x720 screen are 3,600. The old limit, 256, left out
// a 64x48 floor on that screen: the fill then went to the CPU, over a second
// for each frame (#70).
constexpr int64_t kMaxCopies = 8192;

struct Range {
    int x0 = 0, x1 = -1, y0 = 0, y1 = -1;   // copies, both ends included
    int64_t count() const {
        return x1 < x0 || y1 < y0 ? 0 : ((int64_t)x1 - x0 + 1) * ((int64_t)y1 - y0 + 1);
    }
    bool drawable() const { return count() > 0 && count() <= kMaxCopies; }
};

inline Range cover(int x, int y, int w, int h, int pw, int ph) {
    Range r;
    if (w <= 0 || h <= 0 || pw <= 0 || ph <= 0) return r;
    r.x0 = (int)std::floor((double)x / pw);
    r.x1 = (int)std::ceil(((double)x + w) / pw) - 1;
    r.y0 = (int)std::floor((double)y / ph);
    r.y1 = (int)std::ceil(((double)y + h) / ph) - 1;
    return r;
}

} // namespace pattern_tiles

// How canvas arguments from JavaScript are read. Shared by jsbridge.cpp and
// v8_fast_runtime.cc, which replaces the same calls on the Vita.
#pragma once
#include "canvas2d.h"
#include "dom_shim.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace canvas_args {

inline dom::Gco gcoByName(std::string_view n) {
    using dom::Gco;
    static constexpr struct { std::string_view name; Gco gco; } kNames[] = {
        {"source-over", Gco::SOURCE_OVER}, {"lighter", Gco::LIGHTER}, {"multiply", Gco::MULTIPLY},
        {"screen", Gco::SCREEN}, {"difference", Gco::DIFFERENCE}, {"darken", Gco::DARKEN},
        {"darker", Gco::DARKEN}, {"copy", Gco::COPY}, {"source-atop", Gco::SOURCE_ATOP},
        {"destination-in", Gco::DESTINATION_IN}, {"__hrpg-subtract", Gco::SUBTRACT},
        {"saturation", Gco::SATURATION}, {"source-in", Gco::SOURCE_IN},
        {"destination-out", Gco::DESTINATION_OUT}, {"destination-over", Gco::DESTINATION_OVER},
        {"destination-atop", Gco::DESTINATION_ATOP}};
    for (const auto &k : kNames)
        if (k.name == n) return k.gco;
    return Gco::OTHER;
}

// r[15] of a batch record, as pixi_walk_fast.js writes it: the blend mode's
// number in bits 0-3, the tint (inverted, so that none is 0) in bits 4-27, a
// smooth texture in bit 28, and from bit 29 up how many places back the record
// with the same picture is. The two must not share a bit: a smooth sprite would
// then be drawn with the picture of the sprite before it.
constexpr int64_t kSmoothPicture = 1 << 28;
constexpr int kSameAsShift = 29;

// The record that many places back has the same picture, and the list of sources
// holds nothing for this one. 0: the source is in the list.
inline int32_t batchSameAs(const double *r, int32_t i) {
    const int64_t back = r[15] >= (double)(1 << kSameAsShift) ? (int64_t)r[15] >> kSameAsShift : 0;
    return back > 0 && back <= i ? (int32_t)back : 0;
}
inline int batchBlend(const double *r) { return (int)((int64_t)r[15] & 15); }

// Transform, alpha, tint and smoothing of one batch record (r[8..15]). As ctx.setTransform
// and globalAlpha do, a value that is not finite leaves the previous one in
// place: passed on, it would reach the GPU as a vertex position.
inline void batchPlacement(const dom::Canvas *dst, const double *r, const canvas2d::DrawItem *prev,
                           canvas2d::DrawItem &it, void (*log)(const char *)) {
    bool ok = true;
    for (int k = 0; k < 6; ++k) {
        it.m[k] = (float)r[8 + k];
        ok = ok && std::isfinite(it.m[k]);
    }
    if (!ok) {
        const dom::CanvasStyle &s = dst->state;
        const float now[6] = {s.m00, s.m01, s.m10, s.m11, s.m02, s.m12};
        std::memcpy(it.m, prev ? prev->m : now, sizeof(it.m));
        static unsigned n = 0;
        if (log && (++n <= 8 || (n & 1023u) == 0)) {
            char line[120];
            std::snprintf(line, sizeof(line), "[gpu-batch] transform not finite, ignored n=%u dw=%d dh=%d\n",
                          n, it.dw, it.dh);
            log(line);
        }
    }
    it.smooth = ((int64_t)r[15] & kSmoothPicture) && canvas2d::resizes(it.m[0], it.m[1], it.m[2], it.m[3]);
    it.tint = 0xFFFFFFu ^ (((uint32_t)(int64_t)r[15] >> 4) & 0xFFFFFFu);
    it.alpha = (float)r[14];
    if (!std::isfinite(it.alpha)) it.alpha = prev ? prev->alpha : dst->state.globalAlpha;
}

} // namespace canvas_args

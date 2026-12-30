#pragma once
// A PNG or WebP straight to one 16-bit texture, a few rows at a time.
//
// The usual way holds the whole picture as 32-bit pixels first: one block of
// 3.3 MB for a 960x880 character sheet. On a map with dozens of them a
// fragmented heap has no such block left. Reading the file twice, once for the
// format and once for the pixels, needs only the finished half-size picture.
// Slower, so only for when memory is short. The pixels are the same.
#include "host_iface.h"
#include "image_coverage.h"
#include "quiet_bytes.h"
#include "tex16.h"
#include <algorithm>
#include <memory>

namespace png_pack16 {

using Bytes = canvas2d::Bytes;

inline bool decode(const uint8_t *png, size_t size, int w, int h,
                   Bytes &out, uint8_t &fmt,
                   std::shared_ptr<canvas2d::ImageCoverage> *coverage) {
    struct Ctx {
        int w, h;
        uint8_t fmt;
        uint8_t *dst;
        canvas2d::ImageCoverage *coverage;
    } c{w, h, tex16::k565, nullptr, coverage ? coverage->get() : nullptr};
    auto onBegin = [](void *p, int iw, int ih) -> int {
        const Ctx *s = static_cast<const Ctx *>(p);
        return iw == s->w && ih == s->h;
    };
    auto look = [](void *p, int, int n, uint8_t *rows) -> int {
        Ctx *s = static_cast<Ctx *>(p);
        // 565, 5551, 4444: the one that can hold more has the higher number.
        s->fmt = std::max(s->fmt, tex16::classify(rows, (size_t)s->w * n));
        return 1;
    };
    auto pack = [](void *p, int y, int n, uint8_t *rows) -> int {
        Ctx *s = static_cast<Ctx *>(p);
        tex16::premultiplyAndClassify(rows, (size_t)s->w * n);
        if (s->coverage) s->coverage->addRows(reinterpret_cast<const dom::RGBA *>(rows), y, n);
        tex16::pack(rows, s->dst + (size_t)y * s->w * 2u, s->w, n, y, s->fmt);
        return 1;
    };
    static_assert(tex16::k565 < tex16::k5551 && tex16::k5551 < tex16::k4444, "format order");
    // Taken before the first pass, which lasts long enough for others to take it.
    if (!out.alloc((size_t)w * h * 2u)) return false;
    c.dst = out.data();
    if (host::decodePictureStrips(png, size, 64, onBegin, look, &c) != 1 ||
        host::decodePictureStrips(png, size, 64, onBegin, pack, &c) != 1) {
        out.reset();
        return false;
    }
    fmt = c.fmt;
    return true;
}

} // namespace png_pack16

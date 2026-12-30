#pragma once
// Bitmap.rotateHue() for straight RGBA pixels, and a way to have it done while
// a picture is decoded.
//
// MV loads a recoloured picture and then calls bitmap.rotateHue(hue): on the
// Vita the picture came back from the GPU, was recoloured on the game thread
// and went up again as 32-bit: 0.5-1 s for one battle animation sheet
// (Demons Roots; nearly every MV game has 20 or more of them). Instead the
// hue goes into the kept PNG as a private chunk right after IHDR, and every
// decode applies it. The kept PNG is also what evicted textures are rebuilt
// from and what equal pictures are matched by, so both stay right by themselves.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>

#include "shared_bytes.h"

namespace hue_rotate {

inline double normalized(double offset) {
    if (offset == 0.0 || !std::isfinite(offset)) return 0.0;
    return std::fmod(std::fmod(offset, 360.0) + 360.0, 360.0);
}

// One straight colour, as MV's rgbToHsl + hslToRgb do it. `off` in (0, 360).
inline void rotate(double off, uint8_t *c) {
    const double r = c[0], g = c[1], b = c[2];
    const double cmin = std::min(r, std::min(g, b));
    const double cmax = std::max(r, std::max(g, b));
    const double delta = cmax - cmin;
    if (delta <= 0.0) return;
    const double l = (cmin + cmax) * 0.5;
    double h = 0.0;
    if (r == cmax) h = 60.0 * std::fmod((g - b) / delta + 6.0, 6.0);
    else if (g == cmax) h = 60.0 * ((b - r) / delta + 2.0);
    else h = 60.0 * ((r - g) / delta + 4.0);
    const double denom = 255.0 - std::fabs(2.0 * l - 255.0);
    if (denom <= 0.0) return;
    const double s = delta / denom;
    h = std::fmod(h + off, 360.0);
    if (h < 0.0) h += 360.0;
    const double cc = denom * s;
    const double x = cc * (1.0 - std::fabs(std::fmod(h / 60.0, 2.0) - 1.0));
    const double m = l - cc * 0.5;
    const double cm = cc + m, xm = x + m;
    double nr, ng, nb;
    if (h < 60.0)       { nr = cm; ng = xm; nb = m; }
    else if (h < 120.0) { nr = xm; ng = cm; nb = m; }
    else if (h < 180.0) { nr = m;  ng = cm; nb = xm; }
    else if (h < 240.0) { nr = m;  ng = xm; nb = cm; }
    else if (h < 300.0) { nr = xm; ng = m;  nb = cm; }
    else                { nr = cm; ng = m;  nb = xm; }
    auto u8 = [](double v) -> uint8_t {
        if (!(v > 0.0)) return 0;
        if (v >= 255.0) return 255;
        return (uint8_t)std::nearbyint(v);
    };
    c[0] = u8(nr); c[1] = u8(ng); c[2] = u8(nb);
}

// Remembers recent colours: neighbouring pixels repeat, the maths is slow.
class Rotator {
public:
    explicit Rotator(double offset) : off_(normalized(offset)) {
        std::memset(key_, 0xff, sizeof(key_));
    }
    explicit operator bool() const { return off_ != 0.0; }
    void colour(uint8_t *c) {
        const uint32_t k = (uint32_t)c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16;
        const uint32_t i = (k * 2654435761u) >> 22;
        if (key_[i] != k) {
            uint8_t v[4] = {c[0], c[1], c[2], 0};
            rotate(off_, v);
            key_[i] = k;
            std::memcpy(&val_[i], v, 4);
        }
        const uint8_t *v = reinterpret_cast<const uint8_t *>(&val_[i]);
        c[0] = v[0]; c[1] = v[1]; c[2] = v[2];
    }
    void straightRows(uint8_t *rgba, size_t count) {
        for (size_t i = 0; i < count; ++i)
            if (rgba[i * 4 + 3]) colour(rgba + i * 4);
    }

private:
    double off_;
    uint32_t key_[1024], val_[1024];
};

// Private chunk "hrPg" (ancillary, private), 8 bytes: the hue as a double.
static constexpr size_t kAfterIhdr = 8 + 25, kTagSize = 12 + 8;

inline bool isPng(const uint8_t *d, size_t n) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    return n > kAfterIhdr + 12 && std::memcmp(d, sig, 8) == 0 &&
           d[8] == 0 && d[9] == 0 && d[10] == 0 && d[11] == 13 &&
           std::memcmp(d + 12, "IHDR", 4) == 0;
}

inline double tagged(const uint8_t *d, size_t n) {
    if (n < kAfterIhdr + kTagSize || !isPng(d, n) ||
        std::memcmp(d + kAfterIhdr, "\0\0\0\x08hrPg", 8) != 0) return 0.0;
    double hue;
    std::memcpy(&hue, d + kAfterIhdr + 8, 8);
    return hue;
}

// A copy of the PNG that decodes with its hue rotated; empty when the bytes
// are not a PNG or memory is short (the caller keeps the plain picture).
inline SharedBytes tag(const SharedBytes &png, double offset) {
    if (normalized(offset) == 0.0 || !isPng(png.data(), png.size()) ||
        tagged(png.data(), png.size()) != 0.0) return SharedBytes();
    const size_t n = png.size() + kTagSize;
    uint8_t *out = new (std::nothrow) uint8_t[n];
    if (!out) return SharedBytes();
    std::memcpy(out, png.data(), kAfterIhdr);
    uint8_t *t = out + kAfterIhdr;
    std::memcpy(t, "\0\0\0\x08hrPg", 8);
    std::memcpy(t + 8, &offset, 8);
    uint32_t crc = ~0u;
    for (int i = 4; i < 16; ++i) {
        crc ^= t[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    crc = ~crc;
    for (int i = 0; i < 4; ++i) t[16 + i] = (uint8_t)(crc >> (24 - 8 * i));
    std::memcpy(t + kTagSize, png.data() + kAfterIhdr, png.size() - kAfterIhdr);
    return SharedBytes::adopt(out, n, [out] { delete[] out; });
}

} // namespace hue_rotate

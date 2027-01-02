// Picture and archive work of the game packer, called from hrpack.py.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <unordered_set>
#include <vector>
#include <webp/decode.h>
#include <webp/encode.h>
#include "hpic.h"
#include "tex16.h"
#include "audio_encode.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "stb_image.h"

typedef std::vector<uint8_t> Buf;

extern "C" {
struct HpOptions {
    int32_t mode;          // 0 no loss, 1 the pixels the Vita shows today, 2 GPU blocks where they pass, 3 or lossy WebP if smaller,
                           // 4 the smallest of these that keeps the fine detail (see lostDetail)
    int32_t webp;          // lossless WebP allowed (else a picture that must stay lossless stays as it is)
    int32_t storedW, storedH;   // keep it at this size (0: full size)
    float shown;           // size on the Vita's screen / size in the game, at most 1
    float minPsnr, minSsim;     // what a GPU-block picture must reach at that size
    int32_t drawn;              // the game only draws it: marked GPU blocks where they pass, for a half or a quarter of the
                                // graphics memory, even if another form is smaller
    int32_t speed;              // 0 standard (default: Zstd 11, WebP method 2), 1 fast (Zstd 5, WebP method 1), 2 max (Zstd 19, WebP method 4 + sharp_yuv)
};
// Below this the MV/MZ runtime makes an ordinary texture anyway (gpu_blocks.h).
static const size_t DRAWN_PIXELS = 262144;
struct HpResult {
    uint8_t *data;
    uint64_t size;
    int32_t kind;          // 0 original, 1 lossless WebP, 2 16-bit, 3 GPU blocks, 4 lossy WebP
    int32_t width, height, storedW, storedH, colours;
    float psnr, ssim;      // of the result, at the size shown
    float bcPsnr, bcSsim, ditherPsnr, ditherSsim;
    uint64_t losslessSize, ditherSize, bcSize;
};
}

// An animated PNG has an acTL chunk before its first picture data. Packing it
// would keep only the first frame, and plugins read its chunks themselves.
static bool animatedPng(const uint8_t *p, size_t n) {
    if (n < 16 || memcmp(p, "\x89PNG", 4)) return false;
    for (uint64_t at = 8; at + 12 <= n;) {
        const uint32_t len = (uint32_t)p[at] << 24 | p[at + 1] << 16 | p[at + 2] << 8 | p[at + 3];
        if (!memcmp(p + at + 4, "acTL", 4)) return true;
        if (!memcmp(p + at + 4, "IDAT", 4)) return false;
        at += (uint64_t)len + 12;
    }
    return false;
}

static Buf decodeAny(const uint8_t *p, size_t n, int &w, int &h) {
    Buf out;
    if (n > 16 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4)) {
        WebPBitstreamFeatures f;
        if (WebPGetFeatures(p, n, &f) != VP8_STATUS_OK || f.has_animation) return out;
        w = f.width; h = f.height;
        out.resize((size_t)w * h * 4);
        if (!WebPDecodeRGBAInto(p, n, out.data(), out.size(), w * 4)) out.clear();
        return out;
    }
    int c;
    uint8_t *px = stbi_load_from_memory(p, (int)n, &w, &h, &c, 4);
    if (!px) return out;
    out.assign(px, px + (size_t)w * h * 4);
    stbi_image_free(px);
    return out;
}

// The runtime's own scaling of large pictures (jsbridge.cpp runBgScaledPngJob).
static Buf scale(const Buf &src, int sw, int sh, int tw, int th) {
    if (tw == sw && th == sh) return src;
    Buf out((size_t)tw * th * 4);
    for (int y = 0; y < th; ++y) {
        const float v = std::max(0.f, (y + 0.5f) * (float)sh / (float)th - 0.5f);
        const int y0 = std::min((int)v, sh - 1), y1 = std::min(y0 + 1, sh - 1);
        const unsigned fy = (unsigned)((v - y0) * 256.f);
        for (int x = 0; x < tw; ++x) {
            const float u = std::max(0.f, (x + 0.5f) * (float)sw / (float)tw - 0.5f);
            const int x0 = std::min((int)u, sw - 1), x1 = std::min(x0 + 1, sw - 1);
            const unsigned fx = (unsigned)((u - x0) * 256.f);
            const uint8_t *a = &src[((size_t)y0 * sw + x0) * 4], *b = &src[((size_t)y0 * sw + x1) * 4],
                          *c = &src[((size_t)y1 * sw + x0) * 4], *d = &src[((size_t)y1 * sw + x1) * 4];
            for (int k = 0; k < 4; ++k)
                out[((size_t)y * tw + x) * 4 + k] = (uint8_t)(((a[k] * (256 - fx) + b[k] * fx) * (256 - fy) +
                                                                (c[k] * (256 - fx) + d[k] * fx) * fy + 32768u) >> 16);
        }
    }
    return out;
}

static float psnr(const Buf &a, const Buf &b) {
    double s = 0;
    for (size_t i = 0; i < a.size(); ++i) { const double d = (double)a[i] - b[i]; s += d * d; }
    s /= a.size();
    return s < 1e-6 ? 99.f : (float)(10 * log10(65025 / s));
}
// How well detail survives in the worst places: luma SSIM of 8x8 blocks after
// a 2x2 mean (two Vita pixels are 0.2 mm), the value 99% of blocks reach.
static float ssimLow(const Buf &a, const Buf &b, int w, int h) {
    const int W = w / 2, H = h / 2;
    if (W < 8 || H < 8) return 1;
    std::vector<float> x((size_t)W * H), y(x), all;
    auto luma = [&](const Buf &s, std::vector<float> &o) {
        for (int j = 0; j < H; ++j) for (int i = 0; i < W; ++i) {
            float t = 0;
            for (int k = 0; k < 4; ++k) {
                const uint8_t *p = &s[((size_t)(j * 2 + k / 2) * w + i * 2 + (k & 1)) * 4];
                t += .299f * p[0] + .587f * p[1] + .114f * p[2];
            }
            o[(size_t)j * W + i] = t / 4;
        }
    };
    luma(a, x); luma(b, y);
    for (int j = 0; j + 8 <= H; j += 8) for (int i = 0; i + 8 <= W; i += 8) {
        double ma = 0, mb = 0, aa = 0, bb = 0, ab = 0;
        for (int v = 0; v < 8; ++v) for (int u = 0; u < 8; ++u) {
            const double p = x[(size_t)(j + v) * W + i + u], q = y[(size_t)(j + v) * W + i + u];
            ma += p; mb += q; aa += p * p; bb += q * q; ab += p * q;
        }
        ma /= 64; mb /= 64; aa = aa / 64 - ma * ma; bb = bb / 64 - mb * mb; ab = ab / 64 - ma * mb;
        all.push_back((float)(((2 * ma * mb + 6.5) * (2 * ab + 58.5)) /
                              ((ma * ma + mb * mb + 6.5) * (aa + bb + 58.5))));
    }
    std::nth_element(all.begin(), all.begin() + all.size() / 100, all.end());
    return all[all.size() / 100];
}

// How much fine detail is lost, what people notice first on the Vita: the part of a Laplacian of the luma that the
// copy no longer has, in blocks of 16x16 with any detail. all: over the picture; worst: 90% of the blocks lose less.
struct Lost { float all = 0, worst = 0; };
static Lost lostDetail(const Buf &a, const Buf &b, int w, int h) {
    Lost r;
    if (w < 18 || h < 18) return r;
    auto luma = [](const uint8_t *p) { return .299f * p[0] + .587f * p[1] + .114f * p[2]; };
    auto fine = [&](const Buf &s, int x, int y) {
        const uint8_t *p = &s[((size_t)y * w + x) * 4];
        return luma(p) - (luma(p - 4) + luma(p + 4) + luma(p - w * 4) + luma(p + w * 4)) / 4;
    };
    std::vector<float> all;
    double aa = 0, ab = 0;
    for (int y = 1; y + 17 <= h; y += 16) for (int x = 1; x + 17 <= w; x += 16) {
        double p = 0, q = 0;
        for (int j = 0; j < 16; ++j) for (int i = 0; i < 16; ++i) {
            const float u = fine(a, x + i, y + j);
            p += u * u; q += u * fine(b, x + i, y + j);
        }
        if (p < 64) continue;   // flat: a quarter of a level
        aa += p; ab += q;
        all.push_back((float)(1 - q / p));
    }
    if (all.empty()) return r;
    std::nth_element(all.begin(), all.begin() + all.size() * 9 / 10, all.end());
    r.all = (float)(1 - ab / aa); r.worst = all[all.size() * 9 / 10];
    return r;
}

// The colour of whole areas: the signed error of each channel, averaged over 64x64 pixels (the last ones may be up to
// twice as large). A tint of one level over a dark picture is seen at once, where the same error as noise is not.
static const float MAX_SHIFT = .6f;
static float colourShift(const Buf &a, const Buf &b, int w, int h) {
    float most = 0;
    const int nx = std::max(1, w / 64), ny = std::max(1, h / 64);
    for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
        const int x0 = i * 64, x1 = i + 1 == nx ? w : x0 + 64, y0 = j * 64, y1 = j + 1 == ny ? h : y0 + 64;
        long sum[3] = {};
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) for (int k = 0; k < 3; ++k) {
            const size_t at = ((size_t)y * w + x) * 4 + k;
            sum[k] += (int)b[at] - a[at];
        }
        for (long v : sum) most = std::max(most, fabsf((float)v / ((x1 - x0) * (y1 - y0))));
    }
    return most;
}

// ---- BC1/BC3: principal axis end points, then least squares ----------------
// carry: how much too dark (or light) the blocks before this one came out. End points have 32 or 64 levels, so in a flat
// dark area every block would be off to the same side, which is a tint. On return: what this block hands on.
// area: weight of a block's average against its pixels.
static void bcColour(const uint8_t (*p)[4], uint8_t *o, float *carry, float area, int maxLsIters = 2) {
    float m[3] = {}, cv[3][3] = {}, ax[3] = {1, 1, 1};
    for (int i = 0; i < 16; ++i) for (int k = 0; k < 3; ++k) m[k] += p[i][k] * (1.f / 16.f);
    for (int i = 0; i < 16; ++i) for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b)
        cv[a][b] += (p[i][a] - m[a]) * (p[i][b] - m[b]);
    for (int it = 0; it < 4; ++it) {
        float t[3] = {};
        for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b) t[a] += cv[a][b] * ax[b];
        const float l = std::max({fabsf(t[0]), fabsf(t[1]), fabsf(t[2]), 1e-6f});
        for (int k = 0; k < 3; ++k) ax[k] = t[k] / l;
    }
    const float nn = ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2];
    const float invNn = nn > 0 ? 1.f / nn : 1.f;
    float lo = 1e9f, hi = -1e9f, e0[3], e1[3];
    for (int i = 0; i < 16; ++i) {
        const float d = ((p[i][0] - m[0]) * ax[0] + (p[i][1] - m[1]) * ax[1] + (p[i][2] - m[2]) * ax[2]) * invNn;
        lo = std::min(lo, d); hi = std::max(hi, d);
    }
    for (int k = 0; k < 3; ++k) { e0[k] = m[k] + ax[k] * hi; e1[k] = m[k] + ax[k] * lo; }
    auto quant = [](const float *e) {
        auto c = [](float v, int l) { return (int)std::clamp(v * l * (1.f / 255.f) + .5f, 0.f, (float)l); };
        return (uint16_t)(c(e[0], 31) << 11 | c(e[1], 63) << 5 | c(e[2], 31));
    };
    // Exact bit-for-bit match with hpic.h (q * 255 / 31 and q * 255 / 63) via tiny L1 lookup tables.
    static constexpr uint8_t kExp5[32] = {
        0, 8, 16, 24, 32, 41, 49, 57, 65, 74, 82, 90, 98, 106, 115, 123,
        131, 139, 148, 156, 164, 172, 180, 189, 197, 205, 213, 222, 230, 238, 246, 255
    };
    static constexpr uint8_t kExp6[64] = {
        0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60,
        64, 68, 72, 76, 80, 85, 89, 93, 97, 101, 105, 109, 113, 117, 121, 125,
        129, 133, 137, 141, 145, 149, 153, 157, 161, 165, 170, 174, 178, 182, 186, 190,
        194, 198, 202, 206, 210, 214, 218, 222, 226, 230, 234, 238, 242, 246, 250, 255
    };
    // The colours a GPU makes of two end points, one channel.
    auto levels = [&](int q0, int q1, int max, int *c) {
        c[0] = max == 63 ? kExp6[q0] : kExp5[q0];
        c[1] = max == 63 ? kExp6[q1] : kExp5[q1];
        c[2] = (2 * c[0] + c[1]) / 3; c[3] = (c[0] + 2 * c[1]) / 3;
    };
    auto expand = [&](uint16_t c, int *r) {
        r[0] = kExp5[c >> 11]; r[1] = kExp6[(c >> 5) & 63]; r[2] = kExp5[c & 31];
    };
    static const float weight[4] = {1, 0, 2 / 3.f, 1 / 3.f};
    static const int maxima[3] = {31, 63, 31};
    const float in[3] = {carry[0], carry[1], carry[2]};
    float bestCost = -1;
    // One pair of end points: nearest colours, and what it costs with the average of the block counted extra.
    auto attempt = [&](uint16_t a, uint16_t b, int *index) {
        if (a < b) std::swap(a, b);
        int c[4][3];
        expand(a, c[0]); expand(b, c[1]);
        for (int k = 0; k < 3; ++k) { c[2][k] = (2 * c[0][k] + c[1][k]) / 3; c[3][k] = (c[0][k] + 2 * c[1][k]) / 3; }
        uint32_t bits = 0;
        long err = 0, sum[3] = {};
        const int nlev = a == b ? 1 : 4;
        for (int i = 0; i < 16; ++i) {
            long be = 1 << 30; int bi = 0;
            for (int j = 0; j < nlev; ++j) {
                const long d0 = c[j][0] - p[i][0], d1 = c[j][1] - p[i][1], d2 = c[j][2] - p[i][2];
                const long s = d0 * d0 + d1 * d1 + d2 * d2;
                if (s < be) { be = s; bi = j; }
            }
            err += be; bits |= (uint32_t)bi << (2 * i); index[i] = bi;
            for (int k = 0; k < 3; ++k) sum[k] += c[bi][k] - p[i][k];
        }
        float cost = (float)err, off[3];
        for (int k = 0; k < 3; ++k) { off[k] = in[k] - sum[k] * (1.f / 16.f); cost += area * 16 * off[k] * off[k]; }
        if (bestCost < 0 || cost < bestCost) {
            bestCost = cost; memcpy(o, &a, 2); memcpy(o + 2, &b, 2); memcpy(o + 4, &bits, 4);
            memcpy(carry, off, sizeof(off));
        }
        return a;
    };
    for (int it = 0; it < maxLsIters; ++it) {
        uint16_t a = quant(e0), b = quant(e1);
        if (a < b) { std::swap(a, b); std::swap(e0, e1); }
        int index[16];
        attempt(a, b, index);
        if (a != b) {
            // The same indices with each end point rounded up or down, for the best sum of pixel and average error.
            uint16_t na = 0, nb = 0;
            for (int k = 0; k < 3; ++k) {
                const int f0 = (int)std::clamp(floorf(e0[k] * maxima[k] / 255.f), 0.f, maxima[k] - 1.f),
                          f1 = (int)std::clamp(floorf(e1[k] * maxima[k] / 255.f), 0.f, maxima[k] - 1.f);
                float least = 1e30f; int q0 = f0, q1 = f1;
                for (int t = 0; t < 4; ++t) {
                    int c[4]; long err = 0, sum = 0;
                    levels(f0 + (t & 1), f1 + (t >> 1), maxima[k], c);
                    for (int i = 0; i < 16; ++i) { const long d = c[index[i]] - p[i][k]; err += d * d; sum += d; }
                    const float off = in[k] - sum / 16.f, cost = err + area * 16 * off * off;
                    if (cost < least) { least = cost; q0 = f0 + (t & 1); q1 = f1 + (t >> 1); }
                }
                const int shift = k == 0 ? 11 : k == 1 ? 5 : 0;
                na |= (uint16_t)(q0 << shift); nb |= (uint16_t)(q1 << shift);
            }
            int unused[16];
            attempt(na, nb, unused);
        }
        float aa = 0, ab = 0, bb = 0, ap[3] = {}, bp[3] = {};
        for (int i = 0; i < 16; ++i) {
            const float x = weight[index[i]], y = 1 - x;
            aa += x * x; ab += x * y; bb += y * y;
            for (int k = 0; k < 3; ++k) { ap[k] += x * p[i][k]; bp[k] += y * p[i][k]; }
        }
        const float det = aa * bb - ab * ab;
        if (fabsf(det) < 1e-4f) break;
        for (int k = 0; k < 3; ++k) { e0[k] = (ap[k] * bb - bp[k] * ab) / det; e1[k] = (bp[k] * aa - ap[k] * ab) / det; }
    }
    // Nearly flat blocks: one colour between two end points, which comes within a level of any colour.
    float range = 0;
    for (int k = 0; k < 3; ++k) {
        int l = 255, g = 0;
        for (int i = 0; i < 16; ++i) { l = std::min<int>(l, p[i][k]); g = std::max<int>(g, p[i][k]); }
        range = std::max(range, (float)(g - l));
    }
    if (range <= 8) {
        uint16_t a = 0, b = 0;
        int c[4], shown[3];
        for (int k = 0; k < 3; ++k) {
            const float want = m[k] + std::clamp(in[k], -1.f, 1.f);
            const int at = (int)(want * maxima[k] / 255.f);
            float least = 1e30f; int q0 = 0, q1 = 0;
            for (int x = std::max(0, at - 1); x <= std::min(maxima[k], at + 2); ++x)
                for (int y = std::max(0, at - 1); y <= std::min(maxima[k], at + 2); ++y) {
                    levels(x, y, maxima[k], c);
                    const int mid = c[2];
                    const float d = fabsf(mid - want) + .01f * abs(x - y);
                    if (d < least) { least = d; q0 = x; q1 = y; shown[k] = mid; }
                }
            const int shift = k == 0 ? 11 : k == 1 ? 5 : 0;
            a |= (uint16_t)(q0 << shift); b |= (uint16_t)(q1 << shift);
        }
        float cost = 0, off[3];
        for (int k = 0; k < 3; ++k) {
            float sum = 0;
            for (int i = 0; i < 16; ++i) { const float d = shown[k] - p[i][k]; cost += d * d; sum += d; }
            off[k] = in[k] - sum / 16; cost += area * 16 * off[k] * off[k];
        }
        if (cost < bestCost) {
            // The first end point has to be the larger number; the colour is a third of the way, seen from either.
            const uint32_t bits = a == b ? 0 : a > b ? 0xaaaaaaaau : 0xffffffffu;
            if (a < b) std::swap(a, b);
            memcpy(o, &a, 2); memcpy(o + 2, &b, 2); memcpy(o + 4, &bits, 4);
            memcpy(carry, off, sizeof(off));
        }
    }
    for (int k = 0; k < 3; ++k) carry[k] = std::clamp(carry[k], -12.f, 12.f);
}
// even: keep the colour of whole areas. Costs some size, so only for a picture that needs it.
// rdo: Rate-Distortion Optimization for Zstd-compressed BC1/BC3 (reuses nearby blocks and endpoint pairs
// within a tiny perceptual error budget so Zstd compresses GPU blocks 25-50% smaller on disk while keeping
// exact Vita GPU-native BC1/BC3 VRAM savings).
static Buf encodeBlocks(const Buf &pm, int w, int h, bool alpha, bool even, bool rdo = false, int maxLsIters = 2) {
    const int bw = (w + 3) / 4, bh = (h + 3) / 4;
    const size_t stride = alpha ? 16 : 8;
    Buf o;
    o.reserve((size_t)bw * bh * stride);

    auto evalColourBlock = [](const uint8_t (*p)[4], const uint8_t *blk, long *sumOut) -> long {
        uint16_t a, b; uint32_t bits;
        memcpy(&a, blk, 2); memcpy(&b, blk + 2, 2); memcpy(&bits, blk + 4, 4);
        int c[4][3];
        c[0][0] = (a >> 11) * 255 / 31; c[0][1] = ((a >> 5) & 63) * 255 / 63; c[0][2] = (a & 31) * 255 / 31;
        c[1][0] = (b >> 11) * 255 / 31; c[1][1] = ((b >> 5) & 63) * 255 / 63; c[1][2] = (b & 31) * 255 / 31;
        for (int k = 0; k < 3; ++k) { c[2][k] = (2 * c[0][k] + c[1][k]) / 3; c[3][k] = (c[0][k] + 2 * c[1][k]) / 3; }
        long err = 0;
        if (sumOut) sumOut[0] = sumOut[1] = sumOut[2] = 0;
        for (int i = 0; i < 16; ++i) {
            const int idx = (bits >> (2 * i)) & 3;
            for (int k = 0; k < 3; ++k) {
                const long d = c[idx][k] - p[i][k];
                err += d * d;
                if (sumOut) sumOut[k] += d;
            }
        }
        return err;
    };
    auto evalAlphaBlock = [](const uint8_t (*p)[4], const uint8_t *blk) -> long {
        const int hi = blk[0], lo = blk[1];
        uint64_t bits = 0; memcpy(&bits, blk + 2, 6);
        int pal[8];
        pal[0] = hi; pal[1] = lo;
        if (hi > lo) {
            for (int j = 2; j < 8; ++j) pal[j] = ((8 - j) * hi + (j - 1) * lo) / 7;
        } else {
            for (int j = 2; j < 6; ++j) pal[j] = ((6 - j) * hi + (j - 1) * lo) / 5;
            pal[6] = 0; pal[7] = 255;
        }
        long err = 0;
        for (int i = 0; i < 16; ++i) {
            const long d = pal[(bits >> (3 * i)) & 7] - p[i][3];
            err += d * d;
        }
        return err;
    };

    // Ring buffer of recent pre-expanded endpoint pairs for fast RDO reuse.
    constexpr int kHist = 8;
    struct HistEp { uint16_t a, b; int c[4][3]; int nlev; };
    HistEp hist[kHist] = {};
    int histCount = 0, histHead = 0;

    auto matchCached = [](const uint8_t (*p)[4], const HistEp &h, long limit, uint32_t &bitsOut, long *sumOut) -> long {
        uint32_t bits = 0;
        long err = 0;
        sumOut[0] = sumOut[1] = sumOut[2] = 0;
        for (int i = 0; i < 16; ++i) {
            long be = 1 << 30; int bi = 0;
            for (int j = 0; j < h.nlev; ++j) {
                const long d0 = h.c[j][0] - p[i][0], d1 = h.c[j][1] - p[i][1], d2 = h.c[j][2] - p[i][2];
                const long s = d0 * d0 + d1 * d1 + d2 * d2;
                if (s < be) { be = s; bi = j; }
            }
            err += be;
            if (err >= limit) return limit;
            bits |= (uint32_t)bi << (2 * i);
            sumOut[0] += h.c[bi][0] - p[i][0];
            sumOut[1] += h.c[bi][1] - p[i][1];
            sumOut[2] += h.c[bi][2] - p[i][2];
        }
        bitsOut = bits;
        return err;
    };

    // Floyd and Steinberg's way of handing errors on, between blocks.
    std::vector<float> row((size_t)(bw + 2) * 3), next(row);
    for (int y = 0, by = 0; y < h; y += 4, ++by, row.swap(next), std::fill(next.begin(), next.end(), 0.f))
      for (int x = 0, bx = 0; x < w; x += 4, ++bx) {
        uint8_t p[16][4], b[16];
        const int at = bx + 1;
        const float inCarry[3] = {row[at * 3], row[at * 3 + 1], row[at * 3 + 2]};
        float carry[3] = {inCarry[0], inCarry[1], inCarry[2]};
        for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i)
            memcpy(p[j * 4 + i], &pm[((size_t)std::min(y + j, h - 1) * w + std::min(x + i, w - 1)) * 4], 4);
        if (alpha) {
            int lo = 255, hi = 0;
            uint64_t bits = 0;
            for (auto &q : p) { lo = std::min<int>(lo, q[3]); hi = std::max<int>(hi, q[3]); }
            b[0] = (uint8_t)hi; b[1] = (uint8_t)lo;
            if (hi > lo) for (int i = 0; i < 16; ++i) {
                int be = 999, bi = 0;
                for (int j = 0; j < 8; ++j) {
                    const int v = j == 0 ? hi : j == 1 ? lo : ((8 - j) * hi + (j - 1) * lo) / 7;
                    if (abs(v - p[i][3]) < be) { be = abs(v - p[i][3]); bi = j; }
                }
                bits |= (uint64_t)bi << (3 * i);
            }
            memcpy(b + 2, &bits, 6);
            if (rdo && hi > 0) {
                const long baseA = evalAlphaBlock(p, b);
                const long budgetA = 16 * 12; // ~RMS 3.5/255 alpha tolerance for exact block reuse
                const uint8_t *cand[2] = {
                    bx > 0 ? &o[o.size() - stride] : nullptr,
                    by > 0 ? &o[o.size() - (size_t)bw * stride] : nullptr
                };
                long bestA = baseA + budgetA + 1;
                const uint8_t *pick = nullptr;
                for (const uint8_t *c : cand) if (c) {
                    const long e = evalAlphaBlock(p, c);
                    if (e <= baseA + budgetA && e < bestA) { bestA = e; pick = c; }
                }
                if (pick) memcpy(b, pick, 8);
            }
            if (hi) bcColour(p, b + 8, carry, even, maxLsIters); else { memset(b + 8, 0, 8); carry[0] = carry[1] = carry[2] = 0; }
        } else bcColour(p, b, carry, even, maxLsIters);

        uint8_t *cblk = alpha ? (b + 8) : b;
        const bool hasColour = !alpha || b[0] > 0;
        if (rdo && hasColour) {
            long sumOpt[3];
            const long errOpt = evalColourBlock(p, cblk, sumOpt);
            // 1. Verbatim reuse of left or top 8-byte color block (Zstd collapses matches to ~2 bits).
            const long budgetCopy = 16 * 18;   // ~RMS 2.4/255 per channel
            const uint8_t *nb[2] = {
                bx > 0 ? &o[o.size() - stride] + (alpha ? 8 : 0) : nullptr,
                by > 0 ? &o[o.size() - (size_t)bw * stride] + (alpha ? 8 : 0) : nullptr
            };
            bool reused = false;
            long bestCopyErr = errOpt + budgetCopy + 1;
            const uint8_t *bestCopy = nullptr;
            long bestCopySum[3] = {};
            for (const uint8_t *c : nb) if (c) {
                long sm[3];
                const long e = evalColourBlock(p, c, sm);
                const float drift = std::max({fabsf(sm[0] / 16.f), fabsf(sm[1] / 16.f), fabsf(sm[2] / 16.f)});
                if (e <= errOpt + budgetCopy && drift <= 2.2f && e < bestCopyErr) {
                    bestCopyErr = e; bestCopy = c; memcpy(bestCopySum, sm, sizeof(sm));
                }
            }
            if (bestCopy) {
                memcpy(cblk, bestCopy, 8);
                for (int k = 0; k < 3; ++k) carry[k] = std::clamp(inCarry[k] - bestCopySum[k] / 16.f, -12.f, 12.f);
                reused = true;
            }
            // 2. Endpoint-pair reuse from recent history (cuts endpoint entropy for Zstd).
            if (!reused && histCount > 0) {
                const long budgetEp = 16 * 22; // ~RMS 2.7/255 per channel
                long bestEpErr = errOpt + budgetEp + 1;
                int bestIdx = -1; uint32_t bestBits = 0; long bestSum[3] = {};
                for (int hIdx = 0; hIdx < histCount; ++hIdx) {
                    uint32_t bits; long sm[3];
                    const long e = matchCached(p, hist[hIdx], bestEpErr, bits, sm);
                    if (e < bestEpErr) {
                        const float drift = std::max({fabsf(sm[0] / 16.f), fabsf(sm[1] / 16.f), fabsf(sm[2] / 16.f)});
                        if (drift <= 2.0f) {
                            bestEpErr = e; bestIdx = hIdx; bestBits = bits;
                            memcpy(bestSum, sm, sizeof(sm));
                        }
                    }
                }
                if (bestIdx >= 0) {
                    memcpy(cblk, &hist[bestIdx].a, 2); memcpy(cblk + 2, &hist[bestIdx].b, 2); memcpy(cblk + 4, &bestBits, 4);
                    for (int k = 0; k < 3; ++k) carry[k] = std::clamp(inCarry[k] - bestSum[k] / 16.f, -12.f, 12.f);
                    reused = true;
                }
            }
            if (!reused) {
                uint16_t a, bEp; memcpy(&a, cblk, 2); memcpy(&bEp, cblk + 2, 2);
                if (a < bEp) std::swap(a, bEp);
                HistEp &he = hist[histHead];
                he.a = a; he.b = bEp; he.nlev = (a == bEp) ? 1 : 4;
                he.c[0][0] = (a >> 11) * 255 / 31; he.c[0][1] = ((a >> 5) & 63) * 255 / 63; he.c[0][2] = (a & 31) * 255 / 31;
                he.c[1][0] = (bEp >> 11) * 255 / 31; he.c[1][1] = ((bEp >> 5) & 63) * 255 / 63; he.c[1][2] = (bEp & 31) * 255 / 31;
                for (int k = 0; k < 3; ++k) { he.c[2][k] = (2 * he.c[0][k] + he.c[1][k]) / 3; he.c[3][k] = (he.c[0][k] + 2 * he.c[1][k]) / 3; }
                histHead = (histHead + 1) % kHist;
                if (histCount < kHist) ++histCount;
            }
        }
        if (even) for (int k = 0; k < 3; ++k) {
            row[(at + 1) * 3 + k] += carry[k] * 7 / 16; next[(at - 1) * 3 + k] += carry[k] * 3 / 16;
            next[at * 3 + k] += carry[k] * 5 / 16; next[(at + 1) * 3 + k] += carry[k] / 16;
        }
        o.insert(o.end(), b, b + stride);
    }
    return o;
}

static ZSTD_CCtx *tlsZstdCtx() {
#ifdef __wasm__
    static ZSTD_CCtx *ctx = nullptr;
    if (!ctx) ctx = ZSTD_createCCtx();
    return ctx;
#else
    thread_local struct Holder {
        ZSTD_CCtx *ctx = ZSTD_createCCtx();
        ~Holder() { if (ctx) ZSTD_freeCCtx(ctx); }
    } h;
    return h.ctx;
#endif
}

static int zstdLevelForSpeed(int speed) {
    return speed == 1 ? 5 : speed == 2 ? 19 : 11;
}

static Buf wrapHpic(const Buf &raw, int fmt, int w, int h, int sw, int sh, int zstdLevel = 11) {
    const uint32_t v[5] = {(uint32_t)w, (uint32_t)h, (uint32_t)sw, (uint32_t)sh, (uint32_t)raw.size()};
    Buf o(HPIC_HEADER + ZSTD_compressBound(raw.size()));
    memcpy(o.data(), "HPIC", 4);
    o[4] = 1; o[5] = (uint8_t)fmt; o[6] = o[7] = 0;
    memcpy(&o[8], v, sizeof(v));
    ZSTD_CCtx *z = tlsZstdCtx();
    if (!z) return {};
    ZSTD_CCtx_reset(z, ZSTD_reset_session_only);
    ZSTD_CCtx_setParameter(z, ZSTD_c_compressionLevel, zstdLevel);
    ZSTD_CCtx_setParameter(z, ZSTD_c_windowLog, HPIC_MAX_WINDOW_LOG);
    const size_t n = ZSTD_compress2(z, &o[HPIC_HEADER], o.size() - HPIC_HEADER, raw.data(), raw.size());
    o.resize(ZSTD_isError(n) ? 0 : HPIC_HEADER + n);
    return o;
}
// Direct in-RAM decode of raw 16-bit or BC1/BC3 buffers (bit-for-bit identical to
// readBack(wrapHpic(...)) without wasting CPU on Zstd compress + decompress).
static Buf readBackRaw(const Buf &raw, int fmt, int sw, int sh) {
    Buf px((size_t)sw * sh * 4);
    if (fmt <= HPIC_4444) {
        const size_t rowBytes = (size_t)sw * 2u;
        for (int y = 0; y < sh; ++y)
            hpic_row16(raw.data() + (size_t)y * rowBytes, px.data() + (size_t)y * sw * 4, sw, y, fmt);
    } else {
        const size_t groupBytes = hpic_group_bytes(sw, fmt);
        for (int y = 0, gy = 0; y < sh; y += 4, ++gy) {
            const int rows = std::min(4, sh - y);
            hpic_rows_bc(raw.data() + (size_t)gy * groupBytes, px.data() + (size_t)y * sw * 4, sw, rows, fmt);
        }
    }
    tex16::premultiplyAndClassify(px.data(), (size_t)sw * sh);
    return px;
}
// What the Vita gets from it, through the same decoder: premultiplied.
static Buf readBack(const Buf &hpic, int sw, int sh) {
    struct Ctx { Buf px; int w; } c{Buf((size_t)sw * sh * 4), sw};
    if (hpic.empty() || !hpic_decode_stored(hpic.data(), hpic.size(), 64, [](void *p, int y, int) -> uint8_t * {
            Ctx *c = (Ctx *)p; return &c->px[(size_t)y * c->w * 4]; }, nullptr, &c)) return {};
    tex16::premultiplyAndClassify(c.px.data(), (size_t)sw * sh);
    return std::move(c.px);
}
static Buf lossyWebp(const Buf &premultiplied, int w, int h, float q, int speed = 0) {
    WebPConfig c;
    WebPPicture p;
    WebPMemoryWriter o;
    if (!WebPConfigInit(&c) || !WebPPictureInit(&p)) return {};
    Buf px = premultiplied;
    for (size_t i = 0; i < px.size(); i += 4)
        for (int k = 0; k < 3; ++k) px[i + k] = hpic_straight(px[i + k], px[i + 3], 0);
    c.quality = q;
    c.method = speed == 1 ? 1 : speed == 2 ? 4 : 2;
    c.use_sharp_yuv = speed == 1 ? 0 : 1;
    p.width = w; p.height = h; p.use_argb = 1;
    WebPMemoryWriterInit(&o);
    p.writer = WebPMemoryWrite; p.custom_ptr = &o;
    Buf r;
    if (WebPPictureImportRGBA(&p, px.data(), w * 4) && WebPEncode(&c, &p)) r.assign(o.mem, o.mem + o.size);
    WebPMemoryWriterClear(&o);
    WebPPictureFree(&p);
    return r;
}
static Buf losslessWebp(const Buf &px, int w, int h, size_t maxKeep, int speed = 0) {
    WebPConfig c;
    WebPPicture p;
    WebPMemoryWriter o;
    if (w > 16383 || h > 16383 || !WebPConfigInit(&c) || !WebPPictureInit(&p)) return {};
    c.lossless = 1;
    c.quality = speed == 1 ? 50 : 75;
    c.method = speed == 1 ? 1 : speed == 2 ? 4 : 2;
    c.exact = 1;
    p.width = w; p.height = h; p.use_argb = 1;
    WebPMemoryWriterInit(&o);
    p.writer = WebPMemoryWrite; p.custom_ptr = &o;
    Buf r;
    if (WebPPictureImportRGBA(&p, px.data(), w * 4) && WebPEncode(&c, &p)) r.assign(o.mem, o.mem + o.size);
    WebPMemoryWriterClear(&o);
    WebPPictureFree(&p);
    if (r.empty() || r.size() >= maxKeep) return {};
    int bw, bh;
    if (decodeAny(r.data(), r.size(), bw, bh) != px) r.clear();
    return r;
}

// Fast 1/8th-block-row pre-screen for large (>256 Kpx) images: rejects sharp sprite sheets
// whose BC1/BC3 PSNR is clearly far below minPsnr in ~30 ms instead of spending ~350 ms encoding all blocks.
static bool bcSampleReject(const Buf &stored, int sw, int sh, bool alpha, float minPsnr) {
    if ((size_t)sw * sh <= 262144 || sh < 64) return false;
    const int stepRows = 32; // sample 4 pixel rows every 32 rows (12.5% of image)
    const int bcFmt = alpha ? HPIC_BC3 : HPIC_BC1;
    const size_t groupBytes = hpic_group_bytes(sw, bcFmt);
    Buf strip((size_t)sw * 4 * 4), dec((size_t)sw * 4 * 4);
    double sumSq = 0;
    size_t samples = 0;
    for (int y = 0; y + 4 <= sh; y += stepRows) {
        memcpy(strip.data(), &stored[(size_t)y * sw * 4], strip.size());
        Buf rawBc = encodeBlocks(strip, sw, 4, alpha, false, false, 1);
        if (rawBc.size() < groupBytes) continue;
        hpic_rows_bc(rawBc.data(), dec.data(), sw, 4, bcFmt);
        tex16::premultiplyAndClassify(dec.data(), (size_t)sw * 4);
        for (size_t i = 0; i < strip.size(); ++i) {
            const double d = (double)strip[i] - dec[i];
            sumSq += d * d;
        }
        samples += strip.size();
    }
    if (!samples) return false;
    const double mse = sumSq / samples;
    const float p = mse < 1e-6 ? 99.f : (float)(10 * log10(65025.0 / mse));
    return p < minPsnr - 2.0f;
}

extern "C" {
int hp_probe(const uint8_t *in, uint64_t n, int32_t *w, int32_t *h) {
    int c;
    WebPBitstreamFeatures f;
    if (n > 16 && !memcmp(in, "RIFF", 4)) {
        if (WebPGetFeatures(in, n, &f) != VP8_STATUS_OK || f.has_animation) return 0;
        *w = f.width; *h = f.height; return 1;
    }
    return !animatedPng(in, n) && stbi_info_from_memory(in, (int)n, w, h, &c);
}

int hp_picture(const uint8_t *in, uint64_t n, const HpOptions *opt, HpResult *r) {
    memset(r, 0, sizeof(*r));
    int w = 0, h = 0;
    if (n > 0x7fffffff || animatedPng(in, n)) return 0;
    const Buf px = decodeAny(in, n, w, h);
    if (px.empty()) return 0;
    const size_t count = (size_t)w * h;
    r->width = r->storedW = w; r->height = r->storedH = h;
    r->psnr = 99; r->ssim = 1;
    std::unordered_set<uint32_t> colours;
    for (size_t i = 0; i < count && colours.size() <= 256; ++i) {
        uint32_t c; memcpy(&c, &px[i * 4], 4);
        colours.insert(c >> 24 ? c : 0);
    }
    r->colours = (int)colours.size();
    const int speed = opt->speed;
    const int zLevel = zstdLevelForSpeed(speed);
    const int bcIters = speed == 2 ? 3 : 2;
    Buf best(in, in + n);
    r->losslessSize = n;
    auto drawnBlocks = [&] {
        int sw = w, sh = h;
        if (opt->storedW > 0 && opt->storedW <= w && opt->storedH > 0 && opt->storedH <= h) {
            sw = opt->storedW; sh = opt->storedH;
        }
        if (!opt->drawn || opt->mode < 2 || (size_t)sw * sh < DRAWN_PIXELS || r->colours <= 64 || w > 16384 || h > 16384) return false;
        Buf pm = px;
        tex16::premultiplyAndClassify(pm.data(), count);
        const int vw = std::min(sw, std::max(1, (int)ceilf(w * opt->shown)));
        const int vh = std::min(sh, std::max(1, (int)ceilf(h * opt->shown)));
        const Buf stored = scale(pm, w, h, sw, sh), seen = scale(stored, sw, sh, vw, vh);
        const bool alpha = tex16::classify(stored.data(), (size_t)sw * sh) != tex16::k565;
        const int bcFmt = alpha ? HPIC_BC3 : HPIC_BC1;
        if (speed != 2 && sw == vw && bcSampleReject(stored, sw, sh, alpha, opt->minPsnr)) return false;
        // Verify quality directly in RAM before paying for Zstd compression.
        // Fast mode runs plain even BC directly (faster and never trips colourShift from RDO reuse).
        Buf b, bSeen;
        bool passed = false;
        const bool rdoOrder[2] = { speed != 1, false };
        const int rdoCount = speed == 1 ? 1 : 2;
        for (int ri = 0; ri < rdoCount; ++ri) {
            const bool rdo = rdoOrder[ri];
            Buf rawBc = encodeBlocks(stored, sw, sh, alpha, true, rdo, bcIters);
            const Buf cSeen = scale(readBackRaw(rawBc, bcFmt, sw, sh), sw, sh, vw, vh);
            const float cp = psnr(seen, cSeen);
            if (cp < opt->minPsnr) {
                if (cp < opt->minPsnr - 1.5f) break;
                continue;
            }
            if (colourShift(seen, cSeen, vw, vh) > MAX_SHIFT) continue;
            const Lost l = lostDetail(seen, cSeen, vw, vh);
            if (l.all <= .09f && l.worst <= .43f) {
                Buf cand = wrapHpic(rawBc, bcFmt, w, h, sw, sh, zLevel);
                if (!cand.empty() && cand.size() < n) {
                    b.swap(cand); bSeen = cSeen; r->bcPsnr = cp; passed = true;
                    break;
                }
            }
            if (l.worst > .50f) break;
        }
        if (!passed) return false;
        b[6] = 1;       // the mark: hpic.h of HardRPG 0.8
        r->kind = 3; r->psnr = r->bcPsnr; r->ssim = r->bcSsim = ssimLow(seen, bSeen, vw, vh); r->bcSize = b.size();
        r->storedW = sw; r->storedH = sh;
        best.swap(b);
        return true;
    };
    const bool drawn = drawnBlocks();
    // Up to 1 Mpx: a larger PNG decodes in strips on the Vita, a WebP does not.
    // In fast mode with lossy/16-bit enabled, skip lossless WebP on large (>256 Kpx) images where 16-bit/BC/lossy wins anyway.
    if (!drawn && opt->webp && count <= (1u << 20) && !(speed == 1 && opt->mode > 0 && count > 262144)) {
        Buf l = losslessWebp(px, w, h, best.size(), speed);
        if (!l.empty()) { r->losslessSize = l.size(); best.swap(l); r->kind = 1; }
    }
    // Few colours in flat areas: collision and mask pictures that scripts read
    // pixel by pixel, and they are small anyway. Small ones: 32 bits on the Vita.
    // Layers of a figure that are mostly empty have few colours too, but not that few: see drawnBlocks.
    const bool flat = r->colours <= 256 && r->losslessSize * 8 < count;
    if (!drawn && opt->mode > 0 && !flat && count >= 16384 && w <= 16384 && h <= 16384) {
        Buf pm = px;
        tex16::premultiplyAndClassify(pm.data(), count);
        int sw = w, sh = h;
        if (opt->storedW > 0 && opt->storedW <= w && opt->storedH > 0 && opt->storedH <= h) {
            sw = opt->storedW; sh = opt->storedH;
        }
        const int vw = std::min(sw, std::max(1, (int)ceilf(w * opt->shown)));
        const int vh = std::min(sh, std::max(1, (int)ceilf(h * opt->shown)));
        const Buf stored = scale(pm, w, h, sw, sh), seen = scale(stored, sw, sh, vw, vh);
        const int fmt = tex16::classify(stored.data(), (size_t)sw * sh);
        Buf raw16((size_t)sw * sh * 2);
        tex16::pack(stored.data(), raw16.data(), sw, sh, 0, fmt);
        const Buf dSeen = scale(readBackRaw(raw16, fmt, sw, sh), sw, sh, vw, vh);
        r->ditherPsnr = psnr(seen, dSeen);
        const bool fine = opt->mode == 4;
        auto keeps = [&](const Buf &o, float p, Lost *lostOut = nullptr) {
            if (p < opt->minPsnr) return false;
            if (colourShift(seen, o, vw, vh) > MAX_SHIFT) return false;
            const Lost l = lostDetail(seen, o, vw, vh);
            if (lostOut) *lostOut = l;
            return l.all <= .06f && l.worst <= .25f;
        };
        const bool dOk = !fine || (sw == vw && keeps(dSeen, r->ditherPsnr));
        // Only compute ditherSsim if mode < 4 needs it as a fallback SSIM threshold, or if 16-bit wins.
        bool hasDitherSsim = false;
        auto getDitherSsim = [&]() {
            if (!hasDitherSsim) { r->ditherSsim = ssimLow(seen, dSeen, vw, vh); hasDitherSsim = true; }
            return r->ditherSsim;
        };
        Buf d;
        if (dOk) {
            d = wrapHpic(raw16, fmt, w, h, sw, sh, zLevel);
            r->ditherSize = d.size();
        }
        const bool alpha = fmt != tex16::k565;
        const int bcFmt = alpha ? HPIC_BC3 : HPIC_BC1;
        Buf b, bSeen, winRawBc;
        bool bcOk = false;
        if (opt->mode >= 2 && !(speed != 2 && sw == vw && bcSampleReject(stored, sw, sh, alpha, opt->minPsnr))) {
            const bool rdoOrder[2] = { speed != 1, false };
            const int rdoCount = speed == 1 ? 1 : 2;
            for (int ri = 0; ri < rdoCount; ++ri) {
                const bool rdo = rdoOrder[ri];
                bool hopeless = false;
                for (const bool even : {false, true}) {
                    Buf rawBc = encodeBlocks(stored, sw, sh, alpha, even, rdo, bcIters);
                    const Buf cSeen = scale(readBackRaw(rawBc, bcFmt, sw, sh), sw, sh, vw, vh);
                    const float cp = psnr(seen, cSeen);
                    if (cp < opt->minPsnr) {
                        if (speed == 1 || cp < opt->minPsnr - 1.5f) hopeless = true;
                        break;
                    }
                    if (!even && colourShift(seen, cSeen, vw, vh) > MAX_SHIFT) continue;
                    r->bcPsnr = cp;
                    if (fine) {
                        Lost l;
                        bcOk = keeps(cSeen, cp, &l);
                        if (!bcOk && (speed == 1 || l.worst > .34f)) hopeless = true;
                    } else {
                        const float cs = ssimLow(seen, cSeen, vw, vh);
                        r->bcSsim = cs;
                        bcOk = cs >= opt->minSsim || cs >= getDitherSsim();
                    }
                    if (bcOk) { winRawBc.swap(rawBc); bSeen = cSeen; }
                    break;
                }
                if (bcOk || hopeless) break;
            }
            if (bcOk) {
                b = wrapHpic(winRawBc, bcFmt, w, h, sw, sh, zLevel);
                r->bcSize = b.size();
                if (fine) r->bcSsim = ssimLow(seen, bSeen, vw, vh);
            }
        }
        // Middle: not for a picture the Vita scales down later, which would dither it twice.
        if (bcOk && !b.empty() && b.size() < best.size() && (!dOk || d.empty() || b.size() <= d.size())) {
            best.swap(b); r->kind = 3; r->psnr = r->bcPsnr; r->ssim = r->bcSsim;
            r->storedW = sw; r->storedH = sh;
        } else if (dOk && !d.empty() && d.size() < best.size()) {
            best.swap(d); r->kind = 2; r->psnr = r->ditherPsnr; r->ssim = getDitherSsim();
            r->storedW = sw; r->storedH = sh;
        }
        // Decodes slower than the others, so it has to be worth it.
        static const float small[] = {72, 82, 92}, middle[] = {72, 80, 86, 90, 94, 97};
        bool tooLarge = false, biggerThanBest = false;
        auto tryWebp = [&](float q) {
            Buf l = lossyWebp(stored, sw, sh, q, speed);
            biggerThanBest = l.empty() || l.size() >= best.size();
            tooLarge = l.empty() || l.size() * 5 > best.size() * 4;
            if (tooLarge) return false;
            const uint32_t v[5] = {(uint32_t)w, (uint32_t)h, (uint32_t)sw, (uint32_t)sh, (uint32_t)l.size()};
            Buf p(HPIC_HEADER);
            memcpy(p.data(), "HPIC\1\6\0\0", 8);
            memcpy(&p[8], v, sizeof(v));
            p.insert(p.end(), l.begin(), l.end());
            const Buf lSeen = scale(readBack(p, sw, sh), sw, sh, vw, vh);
            tooLarge = lSeen.empty();
            if (tooLarge) return false;
            const float lp = psnr(seen, lSeen);
            if (lp < opt->minPsnr) return false;
            if (fine) {
                if (!keeps(lSeen, lp)) return false;
            } else {
                const float ls = ssimLow(seen, lSeen, vw, vh);
                if (ls < opt->minSsim && ls < getDitherSsim()) return false;
                r->ssim = ls;
            }
            best.swap(p); r->kind = 4; r->psnr = lp;
            if (fine) r->ssim = ssimLow(seen, lSeen, vw, vh);
            r->storedW = sw; r->storedH = sh;
            return true;
        };
        if (opt->mode == 3) {
            if (speed == 1) {
                if (!tryWebp(82) && !tooLarge) tryWebp(92);
            } else {
                for (float q : small) if (tryWebp(q) || tooLarge) break;
            }
        } else if (fine) {
            // The lowest quality that passes, in at most three tries (two in fast mode); each success is smaller than the one before.
            const Buf before = best;
            HpResult was = *r;
            Buf found;
            HpResult how = was;
            const int maxTries = speed == 1 ? 2 : 3;
            int tries = 0;
            for (int lo = 0, hi = 5; lo <= hi && tries < maxTries; ++tries) {
                const int m = (lo + hi) / 2;
                best = before; *r = was;
                if (tryWebp(middle[m])) { found.swap(best); how = *r; hi = m - 1; }
                else if (tooLarge) {
                    // If q=86 is already >= 16-bit/BC best in standard/fast mode, skip lower-q retries on alpha sprite sheets.
                    if (speed != 2 && m == 2 && biggerThanBest && was.kind > 0) break;
                    hi = m - 1;
                }
                else lo = m + 1;
            }
            if (found.empty()) { best = before; *r = was; } else { best.swap(found); *r = how; }
        }
    }
    r->size = best.size();
    r->data = (uint8_t *)malloc(best.size());
    memcpy(r->data, best.data(), best.size());
    return 1;
}

// For reports: any packed or ordinary picture as straight RGBA at its original size.
int hp_decode(const uint8_t *in, uint64_t n, int32_t *w, int32_t *h, uint8_t **out) {
    HpicInfo i;
    if (hpic_info(in, n, &i)) {
        struct Ctx { uint8_t *p; int w; } c{(uint8_t *)malloc((size_t)i.width * i.height * 4), i.width};
        *w = i.width; *h = i.height; *out = c.p;
        return c.p && hpic_decode(in, n, 64, [](void *p, int y, int) -> uint8_t * {
            return ((Ctx *)p)->p + (size_t)y * ((Ctx *)p)->w * 4; }, nullptr, &c);
    }
    Buf b = decodeAny(in, n, *w, *h);
    *out = b.empty() ? nullptr : (uint8_t *)malloc(b.size());
    if (*out) memcpy(*out, b.data(), b.size());
    return *out != nullptr;
}
// The pixels as they are stored (a picture kept at Vita size: at that size), as straight RGBA. For reports.
int hp_stored(const uint8_t *in, uint64_t n, int32_t *w, int32_t *h, uint8_t **out) {
    HpicInfo i;
    if (!hpic_info(in, n, &i)) return hp_decode(in, n, w, h, out);
    struct Ctx { uint8_t *p; int w; } c{(uint8_t *)malloc((size_t)i.storedWidth * i.storedHeight * 4), i.storedWidth};
    *w = i.storedWidth; *h = i.storedHeight; *out = c.p;
    return c.p && hpic_decode_stored(in, n, 64, [](void *p, int y, int) -> uint8_t * {
        return ((Ctx *)p)->p + (size_t)y * ((Ctx *)p)->w * 4; }, nullptr, &c);
}
void hp_free(void *p) { free(p); }
// For tests and reports: colourShift of two pictures of one size.
float hp_shift(const uint8_t *a, const uint8_t *b, int32_t w, int32_t h) {
    const size_t n = (size_t)w * h * 4;
    return colourShift(Buf(a, a + n), Buf(b, b + n), w, h);
}
// The same for a packed picture and the file it was made from; below 0 when they cannot be compared.
float hp_tint(const uint8_t *in, uint64_t n, const uint8_t *packed, uint64_t m) {
    int w, h, pw = 0, ph = 0, sw, sh;
    HpicInfo i;
    Buf a = decodeAny(in, n, w, h), b;
    if (a.empty()) return -1;
    tex16::premultiplyAndClassify(a.data(), (size_t)w * h);
    if (hpic_info(packed, m, &i)) {
        pw = i.width; ph = i.height; sw = i.storedWidth; sh = i.storedHeight;
        b = readBack(Buf(packed, packed + m), sw, sh);
    } else {
        b = decodeAny(packed, m, pw, ph);
        sw = pw; sh = ph;
        if (!b.empty()) tex16::premultiplyAndClassify(b.data(), (size_t)pw * ph);
    }
    if (b.empty() || pw != w || ph != h) return -1;
    return colourShift(scale(a, w, h, sw, sh), b, sw, sh);
}
// For measurements: GPU blocks of premultiplied pixels, whatever they look like.
int64_t hp_blocks(const uint8_t *px, int32_t w, int32_t h, int32_t alpha, uint8_t *seen) {
    const Buf p(px, px + (size_t)w * h * 4), b = wrapHpic(encodeBlocks(p, w, h, alpha, true), alpha ? HPIC_BC3 : HPIC_BC1, w, h, w, h), o = readBack(b, w, h);
    memcpy(seen, o.data(), o.size());
    return (int64_t)b.size();
}

// The XOR stream of one member of a .rgssad/.rgss2a/.rgss3a archive.
void hp_rgss(uint8_t *p, uint64_t n, uint32_t key) {
    for (uint64_t i = 0; i < n; i += 4) {
        for (int k = 0; k < 4 && i + k < n; ++k) p[i + k] ^= (uint8_t)(key >> (8 * k));
        key = key * 7 + 3;
    }
}
}

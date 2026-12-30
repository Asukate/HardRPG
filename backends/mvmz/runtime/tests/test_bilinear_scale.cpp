#include "tex16.h"
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <vector>

static void referenceRow(const uint8_t *r0, const uint8_t *r1,
                         const int *ix0, const int *ix1,
                         const uint16_t *fx, int tw, unsigned fy, uint8_t *out) {
    const unsigned ify = 256u - fy;
    for (int x = 0; x < tw; ++x) {
        const unsigned w = fx[x], iw = 256u - w;
        const uint8_t *a = r0 + (size_t)ix0[x] * 4u;
        const uint8_t *b = r0 + (size_t)ix1[x] * 4u;
        const uint8_t *c = r1 + (size_t)ix0[x] * 4u;
        const uint8_t *d = r1 + (size_t)ix1[x] * 4u;
        for (int k = 0; k < 4; ++k) {
            const unsigned top = a[k] * iw + b[k] * w;
            const unsigned bot = c[k] * iw + d[k] * w;
            out[x * 4 + k] = (uint8_t)((top * ify + bot * fy + 32768u) >> 16);
        }
    }
}

int main() {
    const int sw = 67;
    const int tws[] = {1, 2, 17, 43, 64};
    std::vector<uint8_t> r0(sw * 4), r1(sw * 4);
    uint32_t seed = 0x13579BDFu;
    for (int i = 0; i < sw * 4; ++i) {
        seed = seed * 1103515245u + 12345u;
        r0[i] = (uint8_t)(seed >> 24);
        seed = seed * 1103515245u + 12345u;
        r1[i] = (uint8_t)(seed >> 24);
    }
    for (int tw : tws) {
        std::vector<int> ix0(tw), ix1(tw);
        std::vector<uint16_t> fx(tw);
        for (int x = 0; x < tw; ++x) {
            float u = (x + 0.5f) * (float)sw / (float)tw - 0.5f;
            if (u < 0.f) u = 0.f;
            int i0 = (int)u;
            if (i0 > sw - 1) i0 = sw - 1;
            ix0[x] = i0;
            ix1[x] = (i0 + 1 < sw) ? (i0 + 1) : (sw - 1);
            fx[x] = (uint16_t)((u - i0) * 256.f);
        }
        for (unsigned fy : {0u, 1u, 128u, 255u}) {
            std::vector<uint8_t> got(tw * 4), want(tw * 4);
            tex16::bilinearRowRgba(r0.data(), r1.data(), ix0.data(), ix1.data(),
                                   fx.data(), tw, fy, got.data());
            referenceRow(r0.data(), r1.data(), ix0.data(), ix1.data(),
                         fx.data(), tw, fy, want.data());
            if (got != want) {
                std::fprintf(stderr, "bilinearRowRgba mismatch tw=%d fy=%u\n", tw, fy);
                return 1;
            }
        }
    }
    // Opaque input must stay opaque (alpha == 255) across all weights.
    for (int i = 0; i < sw; ++i) r0[i * 4 + 3] = r1[i * 4 + 3] = 255;
    std::vector<int> ix0(33), ix1(33);
    std::vector<uint16_t> fx(33);
    for (int x = 0; x < 33; ++x) { ix0[x] = x * 2; ix1[x] = x * 2 + 1; fx[x] = (uint16_t)((x * 37) & 255); }
    std::vector<uint8_t> out(33 * 4);
    tex16::bilinearRowRgba(r0.data(), r1.data(), ix0.data(), ix1.data(), fx.data(), 33, 199, out.data());
    if (tex16::classify(out.data(), 33) != tex16::k565) {
        std::fprintf(stderr, "opaque bilinear output failed k565 check\n");
        return 2;
    }
    // premultiplyAndClassify: opaque, zero-alpha, partial, and mixed blocks.
    {
        auto refPremul = [](std::vector<uint8_t> px) {
            bool hasZero = false, hasPartial = false;
            for (size_t i = 0; i < px.size(); i += 4) {
                unsigned a = px[i + 3];
                if (a == 0) { hasZero = true; px[i] = px[i + 1] = px[i + 2] = 0; }
                else if (a < 255) {
                    hasPartial = true;
                    for (int k = 0; k < 3; ++k) px[i + k] = (uint8_t)((px[i + k] * a + 127u) / 255u);
                }
            }
            return std::pair<uint8_t, std::vector<uint8_t>>(
                hasPartial ? tex16::k4444 : (hasZero ? tex16::k5551 : tex16::k565), px);
        };
        const size_t N = 29; // covers multiple 8-pixel blocks + scalar tail
        // Case 1: all opaque
        std::vector<uint8_t> opaque(N * 4);
        for (size_t i = 0; i < N; ++i) {
            opaque[i * 4 + 0] = (uint8_t)(i * 7 + 1);
            opaque[i * 4 + 1] = (uint8_t)(i * 13 + 2);
            opaque[i * 4 + 2] = (uint8_t)(i * 19 + 3);
            opaque[i * 4 + 3] = 255;
        }
        auto want1 = refPremul(opaque);
        uint8_t gotFmt1 = tex16::premultiplyAndClassify(opaque.data(), N);
        if (gotFmt1 != want1.first || opaque != want1.second) {
            std::fprintf(stderr, "premultiplyAndClassify opaque mismatch\n");
            return 3;
        }
        // Case 2: opaque block + all-zero block + mixed 0/255 block
        std::vector<uint8_t> binary = want1.second;
        for (size_t i = 8; i < 16; ++i) binary[i * 4 + 3] = 0;
        binary[17 * 4 + 3] = 0;
        auto want2 = refPremul(binary);
        uint8_t gotFmt2 = tex16::premultiplyAndClassify(binary.data(), N);
        if (gotFmt2 != want2.first || binary != want2.second) {
            std::fprintf(stderr, "premultiplyAndClassify binary-alpha mismatch\n");
            return 4;
        }
        // Case 3: partial alpha in second block
        std::vector<uint8_t> partial = want1.second;
        partial[10 * 4 + 3] = 128;
        partial[27 * 4 + 3] = 73;
        auto want3 = refPremul(partial);
        uint8_t gotFmt3 = tex16::premultiplyAndClassify(partial.data(), N);
        if (gotFmt3 != want3.first || partial != want3.second) {
            std::fprintf(stderr, "premultiplyAndClassify partial-alpha mismatch\n");
            return 5;
        }
        // Case 4: long rows with opaque, clear and mixed stretches, so every
        // position of a run against the 64-pixel blocks comes up.
        for (int round = 0; round < 400; ++round) {
            auto next = [&] { seed = seed * 1103515245u + 12345u; return seed >> 16; };
            const size_t n = 1 + next() % 700;
            std::vector<uint8_t> px(n * 4);
            for (size_t i = 0; i < n;) {
                const unsigned kind = next() % (round % 4 == 0 ? 1 : round % 4 == 1 ? 2 : 4);
                for (size_t stop = std::min(n, i + 1 + next() % 200); i < stop; ++i) {
                    for (int k = 0; k < 3; ++k) px[i * 4 + k] = (uint8_t)next();
                    px[i * 4 + 3] = kind == 0 ? 255 : kind == 1 ? 0 : (uint8_t)next();
                }
            }
            auto want = refPremul(px);
            if (tex16::premultiplyAndClassify(px.data(), n) != want.first || px != want.second) {
                std::fprintf(stderr, "premultiplyAndClassify mismatch, round %d\n", round);
                return 6;
            }
        }
    }
    std::puts("bilinear_scale: exact match, opaque preservation, and premultiplyAndClassify ok");
    return 0;
}

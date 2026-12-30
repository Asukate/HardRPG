/* HPIC: a picture the HardRPG game packer has already prepared for the Vita.
 *
 * The file keeps its original name (img/pictures/x.png); like JPEG and WebP
 * under a .png name, it is recognised by its first bytes. The payload is one
 * zstd stream of ready pixels in rows from the top, premultiplied:
 *   565 / 5551 / 4444  what the MV/MZ runtime makes of a PNG today (tex16.h,
 *                      the same 4x4 dither), so the picture on screen is the
 *                      one the unpacked game shows;
 *   BC1 / BC3          4x4 GPU blocks (lossy), half a byte / one byte a pixel.
 *   WebP               a lossy WebP file, for the smallest size.
 * All but WebP only need one strip of rows and the zstd window (256 KB) to
 * decode, however large the picture is.
 *
 * A picture may be stored at the size the Vita shows it (a 1280x720 screen is
 * drawn at 960x540). The game still sees the original width and height: the
 * runtime gives the GPU the stored pixels and stretches them over the original
 * rectangle; anything that needs CPU pixels gets them at the original size.
 *
 * Header, little-endian, 28 bytes:
 *   "HPIC" | version 1 | format | u16 marks | u32 width | u32 height (as the game
 *   sees it) | u32 stored width | u32 stored height | u32 raw bytes
 *
 * Marks: 1 = GPU blocks the game only draws, so the MV/MZ runtime may give them
 * to the graphics chip as they are (gpu_blocks.h). Others are 0 and ignored.
 *
 * Shared by the MV/MZ runtime (C++) and the RGSS SDL shim (C): the copy in
 * deps/vendor/vita-sdl2-shim/src must stay identical (tests/packer/run.sh).
 * Copyright (C) 2026 Asukate - GNU General Public License v3. */
#ifndef HRPG_HPIC_H
#define HRPG_HPIC_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <webp/decode.h>
#include <zstd.h>

/* The MV/MZ runtime brings its own memory (decode_memory.h). */
#ifndef HPIC_MALLOC
#define HPIC_MALLOC(n) malloc(n)
#define HPIC_FREE(p) free(p)
#endif

enum { HPIC_565 = 1, HPIC_5551 = 2, HPIC_4444 = 3, HPIC_BC1 = 4, HPIC_BC3 = 5, HPIC_WEBP = 6 };
#define HPIC_HEADER 28u
#define HPIC_MAX_WINDOW_LOG 18

typedef struct { int width, height, format, storedWidth, storedHeight; } HpicInfo;

static inline uint32_t hpic_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline int hpic_is(const uint8_t *data, size_t size) {
    return data && size >= HPIC_HEADER && memcmp(data, "HPIC", 4) == 0;
}
/* Bytes of one group of rows: 1 row for 16-bit pixels, 4 rows for blocks. */
static inline size_t hpic_group_bytes(int width, int format) {
    if (format <= HPIC_4444) return (size_t)width * 2u;
    return (size_t)((width + 3) / 4) * (format == HPIC_BC3 ? 16u : 8u);
}
static inline int hpic_info(const uint8_t *data, size_t size, HpicInfo *out) {
    uint32_t w, h, sw, sh, raw;
    int groups;
    if (!hpic_is(data, size) || data[4] != 1 || data[5] < HPIC_565 || data[5] > HPIC_WEBP) return 0;
    w = hpic_u32(data + 8); h = hpic_u32(data + 12);
    sw = hpic_u32(data + 16); sh = hpic_u32(data + 20); raw = hpic_u32(data + 24);
    if (!sw || !sh || w > 16384u || h > 16384u || sw > w || sh > h) return 0;
    out->width = (int)w; out->height = (int)h; out->format = data[5];
    out->storedWidth = (int)sw; out->storedHeight = (int)sh;
    if (data[5] == HPIC_WEBP) return raw == (uint64_t)size - HPIC_HEADER;
    groups = data[5] <= HPIC_4444 ? (int)sh : (int)((sh + 3) / 4);
    return (uint64_t)hpic_group_bytes((int)sw, data[5]) * (uint64_t)groups == raw;
}

/* Premultiplied -> straight, rounded so that premultiplying again gives the
 * value back. `up` also decides the direction of 16-bit expansion below: the
 * runtime dithers what it decodes, and this keeps an already dithered pixel
 * on its level instead of dithering it a second time. */
static inline uint8_t hpic_straight(unsigned c, unsigned a, int up) {
    unsigned v;
    if (a == 0) return 0;
    if (a == 255) return (uint8_t)c;
    v = (c * 255u + (up ? a - 1u : 0u)) / a;
    return (uint8_t)(v > 255u ? 255u : v);
}
static inline uint8_t hpic_expand(unsigned q, unsigned max, int up) {
    return (uint8_t)((q * 255u + (up ? max - 1u : 0u)) / max);
}

static inline void hpic_row16(const uint8_t *src, uint8_t *dst, int width, int y, int format) {
    static const uint8_t bayerUp[4][4] = { /* tex16 threshold below 8 */
        {1, 0, 1, 0}, {0, 1, 0, 1}, {1, 0, 1, 0}, {0, 1, 0, 1}};
    const uint8_t *row = bayerUp[y & 3];
    int x;
    for (x = 0; x < width; ++x, src += 2, dst += 4) {
        const unsigned v = (unsigned)src[0] | ((unsigned)src[1] << 8);
        const int up = row[x & 3];
        if (format == HPIC_565) {
            dst[0] = hpic_expand(v >> 11, 31, up);
            dst[1] = hpic_expand((v >> 5) & 63, 63, up);
            dst[2] = hpic_expand(v & 31, 31, up);
            dst[3] = 255;
        } else if (format == HPIC_5551) {
            if (!(v & 1)) { memset(dst, 0, 4); continue; }
            dst[0] = hpic_expand(v >> 11, 31, up);
            dst[1] = hpic_expand((v >> 6) & 31, 31, up);
            dst[2] = hpic_expand((v >> 1) & 31, 31, up);
            dst[3] = 255;
        } else {
            const unsigned a = (v & 15) * 17u;
            dst[0] = hpic_straight((v >> 12) * 17u, a, up);
            dst[1] = hpic_straight(((v >> 8) & 15) * 17u, a, up);
            dst[2] = hpic_straight(((v >> 4) & 15) * 17u, a, up);
            dst[3] = (uint8_t)a;
        }
    }
}

/* One row of blocks -> `rows` (1..4) rows of straight RGBA. */
static inline void hpic_rows_bc(const uint8_t *src, uint8_t *dst, int width, int rows, int format) {
    const size_t stride = (size_t)width * 4u;
    int x, i, j, k;
    for (x = 0; x < width; x += 4) {
        const int cols = width - x < 4 ? width - x : 4;
        const uint8_t *c;
        unsigned alpha[8], c0, c1;
        uint64_t abits = 0;
        uint32_t bits;
        uint8_t pal[4][4];
        if (format == HPIC_BC3) {
            alpha[0] = src[0]; alpha[1] = src[1];
            for (k = 2; k < 8; ++k)
                alpha[k] = alpha[0] > alpha[1] ? ((8u - k) * alpha[0] + (k - 1u) * alpha[1]) / 7u
                         : k < 6 ? ((6u - k) * alpha[0] + (k - 1u) * alpha[1]) / 5u
                         : k == 6 ? 0u : 255u;
            for (k = 0; k < 6; ++k) abits |= (uint64_t)src[2 + k] << (8 * k);
            src += 8;
        }
        c = src; src += 8;
        c0 = (unsigned)c[0] | ((unsigned)c[1] << 8);
        c1 = (unsigned)c[2] | ((unsigned)c[3] << 8);
        bits = hpic_u32(c + 4);
        for (k = 0; k < 2; ++k) {
            const unsigned v = k ? c1 : c0;
            pal[k][0] = (uint8_t)((v >> 11) * 255u / 31u);
            pal[k][1] = (uint8_t)(((v >> 5) & 63) * 255u / 63u);
            pal[k][2] = (uint8_t)((v & 31) * 255u / 31u);
            pal[k][3] = 255;
        }
        for (k = 0; k < 3; ++k) {
            if (c0 > c1 || format == HPIC_BC3) {
                pal[2][k] = (uint8_t)((2u * pal[0][k] + pal[1][k]) / 3u);
                pal[3][k] = (uint8_t)((pal[0][k] + 2u * pal[1][k]) / 3u);
            } else {
                pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2u);
                pal[3][k] = 0;
            }
        }
        pal[2][3] = 255; pal[3][3] = 255;
        for (j = 0; j < rows; ++j) {
            uint8_t *d = dst + (size_t)j * stride + (size_t)x * 4u;
            for (i = 0; i < cols; ++i, d += 4) {
                const int t = j * 4 + i;
                const uint8_t *p = pal[(bits >> (2 * t)) & 3];
                if (format == HPIC_BC1) {
                    memcpy(d, p, 4);
                } else {
                    const unsigned a = alpha[(abits >> (3 * t)) & 7];
                    d[0] = hpic_straight(p[0], a, 0);
                    d[1] = hpic_straight(p[1], a, 0);
                    d[2] = hpic_straight(p[2], a, 0);
                    d[3] = (uint8_t)a;
                }
            }
        }
    }
}

/* A WebP file as rows, like below. libwebp has no way to hand out rows, so this
 * takes the whole picture; without memory for that, a part of it at a time
 * (an eighth at least), which decodes the file once per part. The two rows more
 * on each side make the colours at the cuts those of the whole picture. */
static inline int hpic_webp_rows(const uint8_t *webp, size_t size, int w, int h, int strip,
                                 uint8_t *(*target)(void *, int, int),
                                 int (*done)(void *, int, int), void *ctx) {
    const size_t stride = (size_t)w * 4u;
    int part = h, from = 0, y;
    uint8_t *buf = NULL;
    while (from < h) {
        const int end = h - from < part ? h : from + part;
        const int top = from ? from - 2 : 0, bottom = h - end < 2 ? h : end + 2;
        WebPDecoderConfig config;
        VP8StatusCode status = VP8_STATUS_OUT_OF_MEMORY;
        if (!buf) buf = (uint8_t *)HPIC_MALLOC(stride * (part < h ? part + 4 : h));
        if (buf) {
            if (!WebPInitDecoderConfig(&config)) break;
            if (part < h) {
                config.options.use_cropping = 1;
                config.options.crop_top = top;
                config.options.crop_width = w;
                config.options.crop_height = bottom - top;
            }
            config.output.colorspace = MODE_RGBA;
            config.output.is_external_memory = 1;
            config.output.u.RGBA.rgba = buf;
            config.output.u.RGBA.stride = (int)stride;
            config.output.u.RGBA.size = stride * (bottom - top);
            status = WebPDecode(webp, size, &config);
            WebPFreeDecBuffer(&config.output);
        }
        if (status == VP8_STATUS_OUT_OF_MEMORY && part > strip && part > h / 8) {
            /* Smaller parts from here on; what was handed out stays right. */
            HPIC_FREE(buf);
            buf = NULL;
            part = (part / 2 + strip - 1) / strip * strip;
            continue;
        }
        if (status != VP8_STATUS_OK) break;
        for (y = from; y < end; y += strip) {
            const int n = end - y < strip ? end - y : strip;
            uint8_t *dst = target(ctx, y, n);
            if (dst) memcpy(dst, buf + (size_t)(y - top) * stride, stride * n);
            if (!dst || (done && !done(ctx, y, n))) break;
        }
        if (y < end) break;
        from = end;
    }
    HPIC_FREE(buf);
    return from >= h;
}

/* Hands out straight RGBA rows at the stored size. `target(ctx, y, n)` returns where rows
 * y..y+n-1 go (tightly packed, width*4 bytes each); `done(ctx, y, n)` (may be
 * null) is told when they are ready and may return 0 to stop. `strip` must be
 * a multiple of 4. Returns 1, or 0 for damaged data or missing memory. */
static inline int hpic_decode_stored(const uint8_t *data, size_t size, int strip,
                              uint8_t *(*target)(void *, int, int),
                              int (*done)(void *, int, int), void *ctx) {
    HpicInfo info;
    ZSTD_DStream *z;
    ZSTD_inBuffer in;
    uint8_t *group;
    size_t groupBytes;
    int y, ok = 0;
    if (!hpic_info(data, size, &info) || strip < 4 || (strip & 3)) return 0;
    if (info.format == HPIC_WEBP) {
        int gotW = 0, gotH = 0;
        return WebPGetInfo(data + HPIC_HEADER, size - HPIC_HEADER, &gotW, &gotH) &&
               gotW == info.storedWidth && gotH == info.storedHeight &&
               hpic_webp_rows(data + HPIC_HEADER, size - HPIC_HEADER, gotW, gotH, strip, target, done, ctx);
    }
    groupBytes = hpic_group_bytes(info.storedWidth, info.format);
    group = (uint8_t *)HPIC_MALLOC(groupBytes);
#ifdef HPIC_ZSTD_MEMORY
    {
        const ZSTD_customMem memory = HPIC_ZSTD_MEMORY;
        z = ZSTD_createDStream_advanced(memory);
    }
#else
    z = ZSTD_createDStream();
#endif
    if (!group || !z) goto end;
    ZSTD_initDStream(z);
    ZSTD_DCtx_setParameter(z, ZSTD_d_windowLogMax, HPIC_MAX_WINDOW_LOG);
    in.src = data + HPIC_HEADER; in.size = size - HPIC_HEADER; in.pos = 0;
    for (y = 0; y < info.storedHeight; y += strip) {
        const int n = info.storedHeight - y < strip ? info.storedHeight - y : strip;
        const int step = info.format <= HPIC_4444 ? 1 : 4;
        uint8_t *dst = target(ctx, y, n);
        int r;
        if (!dst) goto end;
        for (r = 0; r < n; r += step) {
            ZSTD_outBuffer out;
            out.dst = group; out.size = groupBytes; out.pos = 0;
            while (out.pos < out.size) {
                const size_t before = in.pos + out.pos;
                const size_t rc = ZSTD_decompressStream(z, &out, &in);
                if (ZSTD_isError(rc) || (in.pos + out.pos == before && out.pos < out.size)) goto end;
            }
            if (step == 1)
                hpic_row16(group, dst + (size_t)r * info.storedWidth * 4u, info.storedWidth, y + r, info.format);
            else
                hpic_rows_bc(group, dst + (size_t)r * info.storedWidth * 4u, info.storedWidth,
                             n - r < 4 ? n - r : 4, info.format);
        }
        if (done && !done(ctx, y, n)) goto end;
    }
    ok = 1;
end:
    ZSTD_freeDStream(z);
    HPIC_FREE(group);
    return ok;
}

/* Stored rows -> rows of the original size: bilinear, colours weighted by
 * alpha so transparent pixels do not darken edges. */
typedef struct {
    HpicInfo info;
    uint8_t *rows;                /* [strip + 1] stored rows; [0] is the row before the strip */
    uint32_t *xs;                 /* per column: stored column << 8 | share of the next one */
    int next, strip;              /* next original row; rows in one original strip */
    uint8_t *out;                 /* current original strip */
    uint8_t *(*target)(void *, int, int);
    int (*done)(void *, int, int);
    void *ctx;
} HpicScale;

static inline uint8_t *hpic_scale_target(void *p, int y, int n) {
    HpicScale *s = (HpicScale *)p;
    (void)y; (void)n;
    return s->rows + (size_t)s->info.storedWidth * 4u;
}
static inline void hpic_scale_pos(int at, int full, int stored, int *first, unsigned *frac) {
    int64_t v = ((int64_t)(2 * at + 1) * stored * 128) / full - 128;   /* 24.8 */
    if (v < 0) v = 0;
    *first = (int)(v >> 8); *frac = (unsigned)(v & 255);
    if (*first >= stored - 1) { *first = stored - 1; *frac = 0; }
}
static inline uint32_t hpic_mix(uint32_t a, uint32_t b, uint32_t f) {   /* four bytes at once */
    const uint32_t m = 0xff00ffu, g = 256 - f;
    return ((((a & m) * g + (b & m) * f + 0x800080u) >> 8) & m) |
           ((((a >> 8) & m) * g + ((b >> 8) & m) * f + 0x800080u) & ~m);
}
static inline int hpic_scale_done(void *p, int y, int n) {
    HpicScale *s = (HpicScale *)p;
    const int w = s->info.width, h = s->info.height, sw = s->info.storedWidth;
    const size_t stride = (size_t)sw * 4u;
    int x, k;
    while (s->next < h) {
        int y0;
        unsigned fy;
        const uint8_t *r0, *r1;
        uint8_t *d;
        const int inStrip = s->next % s->strip;
        hpic_scale_pos(s->next, h, s->info.storedHeight, &y0, &fy);
        if (y0 + (fy ? 1 : 0) >= y + n) break;
        if (!inStrip) {
            s->out = s->target(s->ctx, s->next, h - s->next < s->strip ? h - s->next : s->strip);
            if (!s->out) return 0;
        }
        r0 = s->rows + (size_t)(y0 - y + 1) * stride;
        r1 = fy ? r0 + stride : r0;
        d = s->out + (size_t)inStrip * w * 4u;
        for (x = 0; x < w; ++x, d += 4) {
            const uint8_t *q[4];
            const unsigned fx = s->xs[x] & 255;
            uint32_t v[4], wt[4], a = 0, all;
            float inv;
            q[0] = r0 + (size_t)(s->xs[x] >> 8) * 4u; q[1] = fx ? q[0] + 4 : q[0];
            q[2] = r1 + (q[0] - r0); q[3] = r1 + (q[1] - r0);
            for (k = 0; k < 4; ++k) memcpy(&v[k], q[k], 4);
            all = v[0] & v[1] & v[2] & v[3];
            if (all >> 24 == 255) {
                v[0] = hpic_mix(hpic_mix(v[0], v[1], fx), hpic_mix(v[2], v[3], fx), fy);
                memcpy(d, v, 4);
                continue;
            }
            wt[0] = (256 - fx) * (256 - fy); wt[1] = fx * (256 - fy);
            wt[2] = (256 - fx) * fy; wt[3] = fx * fy;
            for (k = 0; k < 4; ++k) { wt[k] = (wt[k] >> 4) * q[k][3]; a += wt[k]; }
            if (!a) { memset(d, 0, 4); continue; }
            inv = 1.f / (float)a;   /* no integer division on the Vita's processor */
            for (k = 0; k < 3; ++k)
                d[k] = (uint8_t)((float)(wt[0] * q[0][k] + wt[1] * q[1][k] + wt[2] * q[2][k] + wt[3] * q[3][k]) * inv + .5f);
            d[3] = (uint8_t)((a + 2048u) >> 12);
        }
        ++s->next;
        if (s->next % s->strip == 0 || s->next == h) {
            const int first = (s->next - 1) / s->strip * s->strip;
            if (s->done && !s->done(s->ctx, first, s->next - first)) return 0;
        }
    }
    memcpy(s->rows, s->rows + (size_t)n * stride, stride);
    return 1;
}

/* As above, at the size the game sees. */
static inline int hpic_decode(const uint8_t *data, size_t size, int strip,
                              uint8_t *(*target)(void *, int, int),
                              int (*done)(void *, int, int), void *ctx) {
    HpicScale s;
    int ok, x;
    if (!hpic_info(data, size, &s.info)) return 0;
    if (s.info.storedWidth == s.info.width && s.info.storedHeight == s.info.height)
        return hpic_decode_stored(data, size, strip, target, done, ctx);
    s.next = 0; s.strip = strip; s.out = NULL;
    s.target = target; s.done = done; s.ctx = ctx;
    s.rows = (uint8_t *)HPIC_MALLOC((size_t)s.info.storedWidth * 4u * 17u + (size_t)s.info.width * 4u);
    if (!s.rows) return 0;
    s.xs = (uint32_t *)(void *)(s.rows + (size_t)s.info.storedWidth * 4u * 17u);
    for (x = 0; x < s.info.width; ++x) {
        int first;
        unsigned frac;
        hpic_scale_pos(x, s.info.width, s.info.storedWidth, &first, &frac);
        s.xs[x] = (uint32_t)first << 8 | frac;
    }
    ok = hpic_decode_stored(data, size, 16, hpic_scale_target, hpic_scale_done, &s) &&
         s.next == s.info.height;
    HPIC_FREE(s.rows);
    return ok;
}
#endif

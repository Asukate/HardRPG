// Radial gradient fills on the CPU, from a colour table indexed by squared
// distance (part of canvas2d.cpp).
//
// Light plugins (Community_Lighting, Terrax) repaint a mask with a few radial
// gradients every frame. A mask drawn at reduced size is too small for a GPU
// target, and one square root, stop search and float blend per pixel took
// about 140 ms a frame on the Vita (#72, one light of radius 800).
//
// The result is the same, byte for byte, as computing every pixel. A table
// entry covers a small range of squared distances. It is used only when both
// ends of the range fall between the same two stops and give the same colour;
// every channel is monotone in between, so all pixels of the range have it.
// The other entries (a few percent) are marked, and their pixels are computed.

// dst += add, each byte clamped at 255.
static inline void addSaturated(RGBA *dst, RGBA add, int n) {
    int i = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    uint32_t v;
    std::memcpy(&v, &add, 4);
    const uint8x16_t q = vreinterpretq_u8_u32(vdupq_n_u32(v));
    for (; i + 4 <= n; i += 4) {
        uint8_t *p = reinterpret_cast<uint8_t *>(dst + i);
        vst1q_u8(p, vqaddq_u8(vld1q_u8(p), q));
    }
#endif
    for (; i < n; i++) {
        RGBA &d = dst[i];
        d.r = (uint8_t)std::min(255, d.r + add.r);
        d.g = (uint8_t)std::min(255, d.g + add.g);
        d.b = (uint8_t)std::min(255, d.b + add.b);
        d.a = (uint8_t)std::min(255, d.a + add.a);
    }
}

namespace radial {

// No colour a table holds: nothing opaque or additive has alpha 0 and white RGB.
static constexpr uint32_t kCompute = 0x00FFFFFFu;

struct Table {
    float r0 = 0, r1 = 0, globalAlpha = 0;
    bool additive = false;
    std::vector<dom::GradientStop> stops;
    float scale = 0;                 // squared distance -> entry
    std::vector<uint32_t> entries;   // what a pixel gets, or kCompute
    uint32_t lastUse = 0;
};

static bool sameStops(const std::vector<dom::GradientStop> &a, const std::vector<dom::GradientStop> &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i].offset != b[i].offset || std::memcmp(&a[i].color, &b[i].color, 4) != 0) return false;
    return true;
}

static inline float positionAt(const CanvasStyle &s, float d2) {
    return (sqrtf(d2) - s.gradRadius0) / (s.gradRadius1 - s.gradRadius0);
}

// Which pair of stops a position falls between.
static size_t segmentAt(const CanvasStyle &s, float t) {
    size_t i = 0;
    while (i < s.gradientStops.size() && t > s.gradientStops[i].offset) i++;
    return i;
}

static uint32_t entryFor(const CanvasStyle &s, float lo, float hi, bool additive) {
    const float t0 = positionAt(s, lo), t1 = positionAt(s, hi);
    if (segmentAt(s, t0) != segmentAt(s, t1)) return kCompute;
    RGBA a = gradientColorAt(s, t0);
    const RGBA b = gradientColorAt(s, t1);
    if (std::memcmp(&a, &b, 4) != 0) return kCompute;
    a.a = uint8_t(a.a * s.globalAlpha);
    if (additive && a.a != 255) {
        // blendPixel adds colour * alpha to the pixel in floats and then drops
        // the fraction. That is a whole-number addition unless the product
        // sits a rounding error away from a whole number.
        const float sa = a.a / 255.f;
        uint8_t *ch[3] = {&a.r, &a.g, &a.b};
        for (uint8_t *v : ch) {
            const float add = *v * sa, whole = std::floor(add);
            if (add != whole && (add - whole < 0.002f || add - whole > 0.998f)) return kCompute;
            *v = (uint8_t)whole;
        }
    }
    uint32_t e;
    std::memcpy(&e, &a, 4);
    return e;
}

// The table for the current gradient. It does not depend on where the light
// is, so a moving light or a scrolling map keeps using it.
static const Table &tableFor(const CanvasStyle &s, size_t pixels, bool additive) {
    static Table tables[8];
    static uint32_t clock = 0;
    ++clock;
    Table *oldest = &tables[0];
    for (Table &t : tables) {
        if (!t.entries.empty() && t.r0 == s.gradRadius0 && t.r1 == s.gradRadius1 &&
            t.globalAlpha == s.globalAlpha && t.additive == additive && sameStops(t.stops, s.gradientStops)) {
            t.lastUse = clock;
            return t;
        }
        if (t.lastUse < oldest->lastUse) oldest = &t;
    }
    Table &t = *oldest;
    t.r0 = s.gradRadius0; t.r1 = s.gradRadius1;
    t.globalAlpha = s.globalAlpha;
    t.additive = additive;
    t.stops = s.gradientStops;
    t.lastUse = clock;
    const int n = (int)std::max<size_t>(256, std::min<size_t>(16384, pixels / 8));
    t.entries.resize((size_t)n);
    // The last entry holds everything past the outer radius.
    t.scale = (float)(n - 2) / (s.gradRadius1 * s.gradRadius1);
    for (int i = 0; i < n; i++) {
        // A little wider than the entry, for the rounding of the index.
        const float lo = std::max(0.f, (i - 0.01f) / t.scale), hi = (i + 1.01f) / t.scale;
        t.entries[(size_t)i] = entryFor(s, lo, i == n - 1 ? hi * 4.f : hi, additive);
    }
    return t;
}

}

// Fills with the current radial gradient. False: not one this handles.
static bool radialFill(dom::Canvas *c, int x, int y, int w, int h) {
    const CanvasStyle &s = c->state;
    if (!s.hasGradientFill || !s.isRadial || s.hasPatternFill || w <= 0 || h <= 0) return false;
    if (s.hasTransform && (s.m01 != 0.f || s.m10 != 0.f || !(s.m00 > 0.f) || !(s.m11 > 0.f))) return false;
    if (!(s.gradRadius0 >= 0.f) || !(s.gradRadius1 > s.gradRadius0 + 1e-3f) || !(s.gradRadius1 < 1e6f)) return false;
    if (!(s.globalAlpha >= 0.f && s.globalAlpha <= 1.f)) return false;

    // The columns and rows that are painted, and how far each is from the
    // centre. A pixel takes its colour from the whole user-space point under it.
    static std::vector<float> dx2, dy2;
    static std::vector<int> index;
    auto axis = [&](int size, float m, float mt, float inv, int from, int len, float centre,
                    float clip0, float clip1, std::vector<float> &out, int &first) {
        out.clear();
        first = 0;
        const int lo = s.hasTransform ? std::max(0, (int)std::floor(m * from + mt)) : std::max(0, from);
        const int hi = s.hasTransform ? std::min(size, (int)std::ceil(m * (from + len) + mt)) : std::min(size, from + len);
        for (int i = lo; i < hi; i++) {
            if (s.clipping && !(i >= clip0 && i < clip1)) continue;
            int u = i;
            if (s.hasTransform) {
                const float v = inv * (i - mt);
                if (v < from || v >= from + len) continue;
                u = (int)v;
            }
            if (out.empty()) first = i;
            const float d = u - centre;
            out.push_back(d * d);
        }
    };
    const float det = s.m00 * s.m11;
    if (s.hasTransform && fabsf(det) < 1e-9f) return false;
    int x0, y0;
    axis(c->width, s.m00, s.m02, s.m11 / det, x, w, s.gx0, s.clipX, s.clipX + s.clipW, dx2, x0);
    axis(c->height, s.m11, s.m12, s.m00 / det, y, h, s.gy0, s.clipY, s.clipY + s.clipH, dy2, y0);
    const int cols = (int)dx2.size(), rows = (int)dy2.size();
    if (cols == 0 || rows == 0) return true;

    const bool additive = s.gco == dom::Gco::LIGHTER;
    const radial::Table &table = radial::tableFor(s, (size_t)cols * rows, additive);
    const uint32_t *entries = table.entries.data();
    const float scale = table.scale;
    const int last = (int)table.entries.size() - 1;
    index.resize((size_t)cols);
    int *idx = index.data();
    const float *dx = dx2.data();

    for (int j = 0; j < rows; j++) {
        const float dy = dy2[(size_t)j];
        RGBA *row = &px(c, x0, y0 + j);
        int i = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        const float32x4_t vdy = vdupq_n_f32(dy), vscale = vdupq_n_f32(scale);
        const int32x4_t vlast = vdupq_n_s32(last);
        for (; i + 4 <= cols; i += 4)
            vst1q_s32(idx + i, vminq_s32(vlast, vcvtq_s32_f32(vmulq_f32(vaddq_f32(vld1q_f32(dx + i), vdy), vscale))));
#endif
        for (; i < cols; i++)
            idx[i] = (int)std::min((float)last, (dx[i] + dy) * scale);

        for (i = 0; i < cols; i++) {
            const uint32_t e = entries[idx[i]];
            RGBA col;
            if (e == radial::kCompute) {
                col = gradientColorAt(s, radial::positionAt(s, dx[i] + dy));
                col.a = uint8_t(col.a * s.globalAlpha);
                blendPixel(row[i], col, s.gco);
                continue;
            }
            std::memcpy(&col, &e, 4);
            if (!additive) {
                blendPixel(row[i], col, s.gco);
                continue;
            }
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
            uint32_t d;
            std::memcpy(&d, &row[i], 4);
            d = __builtin_arm_uqadd8(d, e);
            std::memcpy(&row[i], &d, 4);
#else
            addSaturated(&row[i], col, 1);
#endif
        }
    }
    return true;
}

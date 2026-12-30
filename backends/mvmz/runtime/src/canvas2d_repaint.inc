// Skips repainting a canvas with the picture it already holds (part of
// canvas2d.cpp).
//
// Light plugins start over every frame: an opaque fill over the whole mask,
// then one radial gradient per light and a tint. While nothing moves, all of
// that ends in the same pixels, and each repaint also costs a texture upload
// (#72: 147 ms a frame on the Vita for a room with two still lights).
//
// The fills since the last full opaque fill are remembered. When the same
// full fill comes again on an unchanged canvas, the fills that follow are
// skipped for as long as each one equals the remembered one. If one differs,
// or if anything is drawn or read before the last one has come, the fills
// skipped so far are done after all (settleRepaint). Only sequences with a
// radial gradient, on canvases drawn by the CPU, are handled.

namespace repaint {

struct Fill {
    int x = 0, y = 0, w = 0, h = 0;
    dom::Gco gco = dom::Gco::SOURCE_OVER;
    float alpha = 1;
    bool transform = false, clip = false, gradient = false, radial = false, vertical = false;
    float m[6] = {1, 0, 0, 1, 0, 0}, clipBox[4] = {0, 0, 0, 0};
    RGBA colour{0, 0, 0, 0};
    float g[6] = {0, 0, 0, 0, 0, 0};   // x0, y0, x1, y1, r0, r1
    std::vector<dom::GradientStop> stops;
};

struct Log {
    const dom::Canvas *owner = nullptr;
    std::vector<Fill> fills;
    size_t at = 0;            // fills of the current repaint that were skipped
    uint32_t version = 0;     // of the canvas after the last remembered fill
    bool radial = false;
};

static constexpr size_t kMaxFills = 128;
// Some, not all, of its fills came. Everything here belongs to the main thread:
// a repaint is under way in the middle of a script, while the render thread is
// still showing the frame before.
static std::atomic<dom::Canvas *> g_unsettled{nullptr};

static Fill fillOf(const CanvasStyle &s, int x, int y, int w, int h) {
    Fill f;
    f.x = x; f.y = y; f.w = w; f.h = h;
    f.gco = s.gco; f.alpha = s.globalAlpha;
    if ((f.transform = s.hasTransform)) {
        const float m[6] = {s.m00, s.m01, s.m10, s.m11, s.m02, s.m12};
        std::copy(m, m + 6, f.m);
    }
    if ((f.clip = s.clipping)) {
        const float b[4] = {s.clipX, s.clipY, s.clipW, s.clipH};
        std::copy(b, b + 4, f.clipBox);
    }
    if ((f.gradient = s.hasGradientFill)) {
        f.radial = s.isRadial; f.vertical = s.gradientVertical;
        const float g[6] = {s.gx0, s.gy0, s.gx1, s.gy1, s.isRadial ? s.gradRadius0 : 0.f, s.isRadial ? s.gradRadius1 : 0.f};
        std::copy(g, g + 6, f.g);
        f.stops = s.gradientStops;
    } else {
        f.colour = {s.fillR, s.fillG, s.fillB, s.fillA};
    }
    return f;
}

static bool same(const Fill &a, const Fill &b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h && a.gco == b.gco && a.alpha == b.alpha &&
           a.transform == b.transform && a.clip == b.clip && a.gradient == b.gradient && a.radial == b.radial &&
           a.vertical == b.vertical && std::equal(a.m, a.m + 6, b.m) && std::equal(a.clipBox, a.clipBox + 4, b.clipBox) &&
           std::memcmp(&a.colour, &b.colour, 4) == 0 && std::equal(a.g, a.g + 6, b.g) && radial::sameStops(a.stops, b.stops);
}

// Leaves nothing of the canvas's old picture.
static bool coversAll(const dom::Canvas *c, const Fill &f) {
    if (f.gradient || f.clip || f.gco != dom::Gco::SOURCE_OVER || f.colour.a != 255 || f.alpha != 1.f) return false;
    if (f.m[1] != 0.f || f.m[2] != 0.f || !(f.m[0] > 0.f) || !(f.m[3] > 0.f)) return false;
    return f.w > 0 && f.h > 0 && f.m[0] * f.x + f.m[4] <= 0.f && f.m[3] * f.y + f.m[5] <= 0.f &&
           f.m[0] * (f.x + f.w) + f.m[4] >= c->width && f.m[3] * (f.y + f.h) + f.m[5] >= c->height;
}

static Log *logOf(const dom::Canvas *c) {
    Log *log = static_cast<Log *>(c->repaint.get());
    return log && log->owner == c && log->version == c->version ? log : nullptr;
}

static void settle() {
    dom::Canvas *c = g_unsettled;
    g_unsettled = nullptr;
    const std::shared_ptr<void> keep = std::move(c->repaint);
    c->repaint.reset();
    const Log *log = static_cast<const Log *>(keep.get());
    if (!log || log->owner != c) return;
    CanvasStyle style;
    std::swap(c->state, style);
    for (size_t i = 0; i < log->at; i++) {
        const Fill &f = log->fills[i];
        CanvasStyle &s = c->state;
        s.gco = f.gco; s.globalAlpha = f.alpha;
        s.hasTransform = f.transform;
        s.m00 = f.m[0]; s.m01 = f.m[1]; s.m10 = f.m[2]; s.m11 = f.m[3]; s.m02 = f.m[4]; s.m12 = f.m[5];
        s.clipping = f.clip;
        s.clipX = f.clipBox[0]; s.clipY = f.clipBox[1]; s.clipW = f.clipBox[2]; s.clipH = f.clipBox[3];
        s.fillR = f.colour.r; s.fillG = f.colour.g; s.fillB = f.colour.b; s.fillA = f.colour.a;
        s.hasGradientFill = f.gradient; s.isRadial = f.radial; s.gradientVertical = f.vertical;
        s.gx0 = f.g[0]; s.gy0 = f.g[1]; s.gx1 = f.g[2]; s.gy1 = f.g[3];
        s.gradRadius0 = f.g[4]; s.gradRadius1 = f.g[5];
        s.gradientStops = f.stops;
        fillRect(c, f.x, f.y, f.w, f.h);
    }
    std::swap(c->state, style);
}

// True when this fill changes nothing and must not be done (now).
static bool skip(dom::Canvas *c, int x, int y, int w, int h) {
    if (g_unsettled && g_unsettled != c) settle();
    if (!c->repaint) return false;
    Log *log = logOf(c);
    if (!log || !log->radial || c->state.hasPatternFill) {
        if (g_unsettled == c) settle();
        return false;
    }
    const Fill f = fillOf(c->state, x, y, w, h);
    const bool underWay = g_unsettled == c;
    if (!same(f, log->fills[underWay ? log->at : 0])) {
        if (underWay) settle();
        return false;
    }
    log->at = underWay ? log->at + 1 : 1;
    g_unsettled = log->at < log->fills.size() ? c : nullptr;
    return true;
}

// A fill is about to be done by the CPU; c->version already counts it.
static void note(dom::Canvas *c, int x, int y, int w, int h) {
    const CanvasStyle &s = c->state;
    Log *log = static_cast<Log *>(c->repaint.get());
    if (s.hasPatternFill) { c->repaint.reset(); return; }
    // Most fills are neither: no work for them.
    const bool may = !s.hasGradientFill && s.gco == dom::Gco::SOURCE_OVER && s.fillA == 255;
    if (!log && !may) return;
    Fill f = fillOf(s, x, y, w, h);
    if (coversAll(c, f)) {
        if (!log || log->owner != c) {
            c->repaint = std::make_shared<Log>();
            log = static_cast<Log *>(c->repaint.get());
            log->owner = c;
        }
        log->fills.clear();
        log->radial = false;
    } else if (!log || log->owner != c || log->version + 1 != c->version || log->fills.size() >= kMaxFills) {
        c->repaint.reset();
        return;
    }
    log->at = 0;
    log->radial = log->radial || (f.gradient && f.radial);
    log->version = c->version;
    log->fills.push_back(std::move(f));
}

// The canvas gets other pixels, or goes away, without a counted draw.
static void forget(dom::Canvas *c) {
    if (g_unsettled == c) g_unsettled = nullptr;
    c->repaint.reset();
}

}

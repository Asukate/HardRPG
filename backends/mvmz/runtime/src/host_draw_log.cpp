#include "host_draw_log.h"
#include "canvas2d.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

// The rules of vita_canvas_backend.cpp.
bool onGpu(const dom::Canvas *c) {
    return !c->preferCpu && dom::gpuSized(c);
}
bool imageBlendOk(dom::Gco g) { return g != dom::Gco::SATURATION && g != dom::Gco::OTHER; }

const char *gcoName(dom::Gco g) {
    static const char *const n[] = {"source-over", "lighter", "multiply", "screen", "difference", "darken",
                                    "copy", "source-atop", "destination-in", "subtract", "saturation",
                                    "source-in", "destination-out", "destination-over", "destination-atop", "other"};
    return (unsigned)g < 16 ? n[(unsigned)g] : "?";
}
std::string size(const dom::Canvas *c) { return std::to_string(c->width) + "x" + std::to_string(c->height); }

struct Sum { uint64_t n = 0; double px = 0; };
unsigned g_frameNo = 0;
struct State {
    bool cpuNewer = true, gpuNewer = false;
    int w = 0, h = 0;
    unsigned made = 0, from = 0, into = 0;   // frame it was made, last drawn from, last drawn into
    uint64_t uses = 0;
};

class CountingBackend : public canvas2d::Backend {
public:
    std::unordered_map<const dom::Canvas *, State> live;
    std::map<std::string, Sum> kinds[4];   // gpu draws, uploads, readbacks, cpu draws
    Sum total[4];
    uint64_t made = 0, freed = 0;

    void canvasCreated(dom::Canvas *c) override {
        State &s = live[c];
        s = State{};
        s.w = c->width; s.h = c->height;
        s.made = g_frameNo;
        ++made;
    }
    void canvasFreed(dom::Canvas *c) override { freed += live.erase(c); }
    void cpuModified(dom::Canvas *c) override {
        if (gpuOp_ == c) { gpuOp_ = nullptr; return; }
        live[c].cpuNewer = true;
    }
    bool syncToCpu(dom::Canvas *c) override {
        if (!gpuOp_) readback(c, c->width, c->height, "full sync");
        return false;
    }
    bool readPixels(dom::Canvas *c, int, int, int w, int h, uint8_t *) override {
        gpuOp_ = nullptr;
        readback(c, w, h, "getImageData", false);
        gpuOp_ = c;   // the CPU path's own syncToCpu is not a second readback
        return false;
    }
    bool fillRect(dom::Canvas *c, int x, int y, int w, int h) override {
        const dom::CanvasStyle &s = c->state;
        const char *what = s.hasPatternFill ? "fill pattern " : s.hasGradientFill ? "fill gradient " : "fill ";
        bool ok = true;
        if (s.gco == dom::Gco::SATURATION) ok = !s.hasGradientFill && !s.hasPatternFill && !s.clipping;
        if (s.hasGradientFill && (s.gradientStops.size() > 4 || std::fabs(s.m01) > 1e-6f)) ok = false;
        if (s.hasPatternFill && (!s.patternCanvas || !s.patternRepeatX || !s.patternRepeatY)) ok = false;
        if (s.gco == dom::Gco::OTHER) ok = false;
        const std::string from = s.hasPatternFill && s.patternCanvas ? " " + size(s.patternCanvas) : "";
        return op(c, s.hasPatternFill ? s.patternCanvas : nullptr, w, h, std::string(what) + gcoName(s.gco) + from, ok, true, x, y);
    }
    bool clearRect(dom::Canvas *c, int, int, int w, int h) override { return op(c, nullptr, w, h, "clear", true); }
    bool drawImage(dom::Canvas *dst, const dom::Canvas *src, int, int, int sw, int sh,
                   int dx, int dy, int dw, int dh) override {
        if (sw == 0 || sh == 0 || dw == 0 || dh == 0) return false;
        const dom::Gco g = dst->state.gco;
        const bool ok = src != dst && sw > 0 && sh > 0 && dw > 0 && dh > 0 && imageBlendOk(g);
        return op(dst, src, dw, dh, std::string("image ") + (g == dom::Gco::OTHER ? dst->state.globalCompositeOperation.c_str() : gcoName(g)) + " " + size(src), ok, true, dx, dy);
    }
    // FH_NODRAW: a run of sprites as the Vita takes it, counted by picture changes (its GPU draws).
    size_t drawImageRun(dom::Canvas *dst, const canvas2d::DrawItem *items, size_t n) override {
        if (!noDraw_ || !onGpu(dst)) return 0;
        size_t runs = 0;
        live[dst].into = g_frameNo;
        for (size_t i = 0; i < n; ++i) used(items[i].src);
        for (size_t i = 0; i < n; ++i) {   // ThreadedVitaBackend::drawImageRun: what cannot be queued
            const canvas2d::DrawItem &it = items[i];
            if (it.src && it.src != dst && it.sw > 0 && it.sh > 0 && it.dw > 0 && it.dh > 0 && it.sx >= 0 && it.sy >= 0 &&
                it.sx + it.sw <= it.src->width && it.sy + it.sh <= it.src->height) continue;
            add(0, "the script waits for the render thread", 0);
        }
        for (size_t i = 0; i < n; ++i)
            if (!i || items[i].src != items[i - 1].src || items[i].gco != items[i - 1].gco) ++runs;
        add(0, "batch " + size(dst) + " GPU draws", 0);
        kinds[0]["batch " + size(dst) + " GPU draws"].n += runs - 1;
        return n;
    }
    bool drawText(dom::Canvas *c, const canvas2d::TextRun &run) override {
        double px = 0;
        for (const auto &g : run.glyphs) px += (double)(g.x1 - g.x0) * (g.y1 - g.y0);
        return op(c, nullptr, (int)px, 1, "text", c->state.gco == dom::Gco::SOURCE_OVER, false);
    }
    bool fillPath(dom::Canvas *c) override { return op(c, nullptr, 1, 1, "path", true, false); }
    bool strokePath(dom::Canvas *c) override { return op(c, nullptr, 1, 1, "stroke", true, false); }
    bool tintBlit(dom::Canvas *dst, const dom::Canvas *src, int, int, int sw, int sh,
                  int, int, int, int, int, int, int, int) override {
        return op(dst, src, sw, sh, "tint " + size(src), true, false);
    }

    bool matrixBlit(dom::Canvas *dst, const dom::Canvas *src, const float *, const int *to, const float *) override {
        return op(dst, src, to[2], to[3], "matrix " + size(src), true, false);
    }
    bool drawTriangles(dom::Canvas *dst, const dom::Canvas *src, const float *t, size_t verts) override {
        double px = 0;
        for (size_t i = 0; i + 3 <= verts; i += 3, t += 12)
            px += std::fabs((t[4] - t[0]) * (t[9] - t[1]) - (t[5] - t[1]) * (t[8] - t[0])) / 2;
        return op(dst, src, (int)std::min(px, 2e9), 1, "triangles " + size(src), imageBlendOk(dst->state.gco), false);
    }

    void used(const dom::Canvas *src) {
        if (!src) return;
        State &s = live[src];
        s.from = g_frameNo;
        ++s.uses;
    }
    void add(int kind, const std::string &key, double px) {
        Sum &s = kinds[kind][key];
        ++s.n; s.px += px;
        ++total[kind].n; total[kind].px += px;
    }

private:
    const bool noDraw_ = getenv("FH_NODRAW") != nullptr;
    const dom::Canvas *gpuOp_ = nullptr;   // canvas of a draw the Vita does on the GPU

    void readback(const dom::Canvas *c, int w, int h, const std::string &why, bool settles = true) {
        auto it = live.find(c);
        if (it == live.end() || !it->second.gpuNewer) return;
        add(2, why + " " + size(c), (double)w * h);
        if (settles) it->second.gpuNewer = false;
    }
    // True: nothing left to draw (FH_NODRAW leaves GPU draws out, to time the scripts alone).
    bool op(dom::Canvas *dst, const dom::Canvas *src, int w, int h, const std::string &what, bool ok,
            bool scaled = true, int x = 0, int y = 0) {
        gpuOp_ = nullptr;
        used(src);
        live[dst].into = g_frameNo;
        const dom::CanvasStyle &s = dst->state;
        double px = std::fabs((double)w * h);
        if (scaled && s.m01 == 0 && s.m10 == 0) {   // the part inside the canvas
            const double x0 = s.m00 * x + s.m02, x1 = s.m00 * (x + w) + s.m02;
            const double y0 = s.m11 * y + s.m12, y1 = s.m11 * (y + h) + s.m12;
            px = std::max(0.0, std::min(std::max(x0, x1), (double)dst->width) - std::max(std::min(x0, x1), 0.0)) *
                 std::max(0.0, std::min(std::max(y0, y1), (double)dst->height) - std::max(std::min(y0, y1), 0.0));
        } else if (scaled) {
            px *= std::fabs((double)s.m00 * s.m11 - (double)s.m01 * s.m10);
        }
        px = std::min(px, (double)dst->width * dst->height);
        State &d = live[dst];
        if (onGpu(dst) && ok) {
            if (d.cpuNewer) add(1, "target " + size(dst), (double)dst->width * dst->height);
            d.cpuNewer = false; d.gpuNewer = true;
            if (src) {
                State &sState = live[src];
                if (sState.cpuNewer) add(1, "source " + size(src), (double)src->width * src->height);
                sState.cpuNewer = false;
            }
            // A clear or an opaque fill of the whole canvas is a hardware clear.
            if (px >= (double)dst->width * dst->height && s.gco == dom::Gco::SOURCE_OVER &&
                (what == "clear" || (what == "fill source-over" && s.fillA == 255 && s.globalAlpha >= 1.f))) px = 0;
            add(0, what + (dst->attachedToDOM ? "" : " -> " + size(dst)), px);
            if (noDraw_) return true;
            gpuOp_ = dst;
            return false;
        }
        if (src) readback(src, src->width, src->height, "used by a CPU draw");
        if (onGpu(dst)) readback(dst, dst->width, dst->height, "no GPU path: " + what);
        d.cpuNewer = true;
        add(3, what, px);
        return false;
    }
};

CountingBackend g_counting;

} // namespace

namespace host_draw_log {

void install() { canvas2d::setBackend(&g_counting); }

// FH_PICLOG=N: every N frames, each live picture and canvas over 32 KB as the Vita keeps it
// (two bytes a pixel; canvases drawn into: four), and when it was last on a drawing.
void pictures(unsigned frameNo, unsigned every) {
    g_frameNo = frameNo;
    if (!every || !frameNo || frameNo % every) return;
    printf("[pic] frame=%u\n", frameNo);
    for (const auto &e : g_counting.live) {
        const dom::Canvas *c = e.first;
        const State &s = e.second;
        if (!c || (int64_t)c->width * c->height < 8192) continue;
        size_t ink = 0;   // rows and columns that hold anything
        int x0 = c->width, x1 = -1, y0 = c->height, y1 = -1;
        bool opaque = true;
        if (c->pixels.size() >= (size_t)c->width * c->height)
            for (int y = 0; y < c->height; ++y)
                for (int x = 0; x < c->width; ++x) {
                    const uint8_t a = c->pixels[(size_t)y * c->width + x].a;
                    if (a != 255) opaque = false;
                    if (!a) continue;
                    ++ink;
                    x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
                }
        printf("[pic]  %dx%d made=%u from=%u into=%u uses=%llu ink=%zu box=%dx%d opaque=%d dom=%d %s\n", c->width, c->height,
               s.made, s.from, s.into, (unsigned long long)s.uses, ink, x1 < x0 ? 0 : x1 - x0 + 1, y1 < y0 ? 0 : y1 - y0 + 1,
               opaque, c->attachedToDOM, c->id.empty() ? "-" : c->id.c_str());
    }
    fflush(stdout);
}

void frame(unsigned frameNo, unsigned every) {
    if (!every || !frameNo || frameNo % every) return;
    static const size_t kTop = getenv("FH_DRAWLOG_TOP") ? (size_t)atoi(getenv("FH_DRAWLOG_TOP")) : 6;
    static const char *const names[] = {"gpu", "upload", "readback", "cpu"};
    double livePx = 0;
    for (const auto &e : g_counting.live) livePx += (double)e.second.w * e.second.h;
    printf("[draw] frame=%u canvases=%zu live=%.1fMpx made=%.2f/f", frameNo, g_counting.live.size(), livePx / 1e6,
           (double)g_counting.made / every);
    for (int k = 0; k < 4; ++k)
        printf(" %s=%.1f/f,%.0fKpx/f", names[k], (double)g_counting.total[k].n / every, g_counting.total[k].px / every / 1000);
    printf("\n");
    for (int k = 0; k < 4; ++k) {
        std::vector<std::pair<std::string, Sum>> v(g_counting.kinds[k].begin(), g_counting.kinds[k].end());
        std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second.px > b.second.px; });
        for (size_t i = 0; i < v.size() && i < kTop; ++i)
            printf("[draw]   %-8s %7.2f/f %8.1fKpx/f  %s\n", names[k], (double)v[i].second.n / every,
                   v[i].second.px / every / 1000, v[i].first.c_str());
        g_counting.kinds[k].clear();
        g_counting.total[k] = Sum{};
    }
    g_counting.made = g_counting.freed = 0;
    fflush(stdout);
}

} // namespace host_draw_log

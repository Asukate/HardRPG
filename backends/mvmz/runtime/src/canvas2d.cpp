// canvas2d.cpp - CPU rasterizer for the MV canvas shim.
#define STB_TRUETYPE_IMPLEMENTATION
#include "hue_rotate.h"
#include "stb_truetype.h"

#include "canvas2d.h"
#include "font_file.h"
#include "image_coverage.h"
#include "additive_runs.h"
// Draws can still be queued on the Vita's render thread when the next canvas
// call runs. tests/test_queued_draws.cpp builds this file with its own queue.
#if defined(VITA) || defined(CANVAS2D_TEST_QUEUE)
#define CANVAS2D_QUEUED_DRAWS 1
#include "vita_render_thread.h"
#endif
#include "apng_player.h"
#include <cstring>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <thread>
#include <unordered_set>
#include <cstdarg>
#include <chrono>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif


#ifdef VITA
extern "C" void vita_log(const char *msg);
#endif

namespace {
// Local append logger. The runtime's logV() is static to vita_main.cpp, so the
// canvas layer needs its own handle on the same log file.
void logCA(const char *fmt, ...) {
    // Through the runtime's log (memory in release builds, the log file in
    // debug runs); this used to open and append to the log file directly.
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
#ifdef VITA
    vita_log(buf);
#else
    fputs(buf, stderr);
#endif
}
} // namespace

namespace canvas2d {

using dom::RGBA;
using dom::Canvas;
using dom::CanvasStyle;

static bool g_lazyGlyphs = true;
static bool g_outlineEdge = true;
void setOutlineEdge(bool on) { g_outlineEdge = on; }
void setLazyGlyphs(bool on) { g_lazyGlyphs = on; }

namespace {

// ---- font atlas cache -----------------------------------------------------

// ASCII 32..126 is packed up front. Every other character is packed into the
// same atlas the first time it is drawn (from the font itself or a fallback
// font that has it), through a pack context kept open for that.
// Outlines of one line width (strokeText), made from the pack's own glyphs as
// they are drawn.
struct OutlinePack {
    struct Cell { int x = 0, y = 0, w = 0, h = 0; };
    float radius = 0.f;          // in atlas pixels
    int pad = 0;                 // border around each glyph, in atlas pixels
    std::vector<uint8_t> bitmap;
    int atlasW = 512, atlasH = 512;
    int x = 0, y = 0, rowH = 0;  // where the next one goes
    std::unordered_map<uint32_t, Cell> cells;
    uint32_t version = 1;
    bool rebuilt = true;
    int dirtyY0 = 0, dirtyY1 = 0;
};

struct GlyphPack {
    stbtt_packedchar chars[96];
    // Every ASCII glyph has its place from the start, but is drawn there when a
    // text first needs it (todo: not yet drawn).
    stbrp_rect places[95];
    bool todo[95] = {};
    std::vector<uint8_t> bitmap;
    int atlasW = 512, atlasH = 512;
    int over = 2;
    float size = 0.f;
    stbtt_pack_context pc{};
    bool open = false;
    std::unordered_map<uint32_t, stbtt_packedchar> extra;   // codepoint -> glyph
    std::vector<uint32_t> extraOrder;
    uint32_t version = 1;        // see TextRun::atlasVersion
    bool rebuilt = true;         // bitmap restarted since the last run
    int dirtyY0 = 0, dirtyY1 = 0;  // rows changed since the last run
    std::map<int, OutlinePack> outlines;   // key: line width in 1/8 pixels
    GlyphPack() = default;
    GlyphPack(const GlyphPack &) = delete;
    GlyphPack &operator=(const GlyphPack &) = delete;
    ~GlyphPack() { if (open) stbtt_PackEnd(&pc); }
};

struct FontAtlas {
    stbtt_fontinfo font;
    std::vector<uint8_t> ttf;
    std::unordered_map<float, GlyphPack> packs;   // key: pixel size
    int hAdvance[96] = {};                        // ASCII 32..126 horizontal advance
    // ASCII this font lacks (some Japanese fonts have no space, MZ's number
    // font has digits only): drawn like any other character, from another font.
    bool noAscii[96] = {};
    bool ownAscii(uint32_t cp) const { return cp >= 32 && cp <= 126 && !noAscii[cp - 32]; }
    // Non-ASCII advances as a fraction of the em (from whichever font draws
    // the character); NaN marks a character no font has.
    std::unordered_map<uint32_t, float> advEm;
    float grid = -1.f;   // see pixelGrid(); -1 until looked at
};

// Fonts tried, in order, for a character the requested font lacks: the
// game's other fonts and the runtime's bundled ones. Loaded on first need,
// bounded to kMaxFallbackTtfBytes via LRU eviction so multi-font CJK games
// (e.g. 60+ MB of bundled TTFs) do not pin every fallback font in RAM forever.
struct FallbackFont {
    std::string path;
    bool unusable = false;
    uint64_t lastUse = 0;
    std::vector<uint8_t> ttf;
    stbtt_fontinfo font;
    std::unordered_set<uint32_t> misses;
    std::vector<uint8_t> cmap;     // character table, read first and kept
    bool cmapTried = false;
    // While `ttf` is a font of our own making, with only the letters drawn so
    // far (loadFewGlyphs): where the file keeps the others.
    bool few = false;
    bool wholeOnly = false;
    std::vector<uint8_t> loca;     // the file's own table of letters
    bool longLoca = false;
    size_t glyfAt = 0, glyfSize = 0;   // in the file
    size_t ownLoca = 0, ownGlyf = 0;   // in ttf
    std::unordered_set<uint32_t> have;
};
constexpr size_t kMaxFallbackTtfBytes = 16u << 20;
std::vector<FallbackFont> g_fallbacks;
uint64_t g_fallbackUseSeq = 0;
std::atomic<uint32_t> g_fallbackLock{0};

struct FallbackGuard {
    bool locked = false;
    explicit FallbackGuard(bool tryOnly = false) {
        if (tryOnly) {
            locked = (g_fallbackLock.exchange(1u, std::memory_order_acquire) == 0u);
        } else {
            // Sleep while waiting: a lower-priority holder on the same Vita
            // core could never finish under a busy loop.
            while (g_fallbackLock.exchange(1u, std::memory_order_acquire) != 0u)
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            locked = true;
        }
    }
    ~FallbackGuard() {
        if (locked) g_fallbackLock.store(0u, std::memory_order_release);
    }
};

// Read only the font's character table from the file, from the subtable stb
// would choose to the end of 'cmap'. One arrow that no font had made a skill
// press in Karryn's Prison read four fonts whole: 5.1 MB, 1.35 s on the Vita.
// Leaves f.cmap empty for a file it cannot follow: that one is loaded whole.
void readCmap(FallbackFont &f) {
    FILE *fp = fopen(f.path.c_str(), "rb");
    if (!fp) return;
    uint8_t b[16];
    auto get = [&](size_t at, size_t n) {
        return fseek(fp, (long)at, SEEK_SET) == 0 && fread(b, 1, n, fp) == n;
    };
    auto u16 = [](const uint8_t *p) { return (size_t)(p[0] << 8 | p[1]); };
    auto u32 = [&](const uint8_t *p) { return u16(p) << 16 | u16(p + 2); };
    size_t start = 0, begin = 0, size = 0;
    bool ok = get(0, 16);
    if (ok && std::memcmp(b, "ttcf", 4) == 0) {     // a collection: its first font
        start = u32(b + 12);
        ok = get(start, 12);
    }
    const uint32_t kind = ok ? (uint32_t)u32(b) : 0;
    ok = kind == 0x00010000u || kind == 0x4F54544Fu /* OTTO */ || kind == 0x74727565u /* true */;
    const size_t tables = ok ? u16(b + 4) : 0;
    for (size_t i = 0; i < tables && !size && get(start + 12 + i * 16, 16); ++i)
        if (u32(b) == 0x636D6170u) { begin = u32(b + 8); size = u32(b + 12); }   // 'cmap'
    if (size >= 4 && size <= (4u << 20)) {
        std::vector<uint8_t> t(size);
        if (fseek(fp, (long)begin, SEEK_SET) == 0 && fread(t.data(), 1, size, fp) == size) {
            size_t sub = 0;
            for (size_t i = 0, r = 4; i < u16(&t[2]) && r + 8 <= size; ++i, r += 8) {
                const size_t platform = u16(&t[r]), enc = u16(&t[r + 2]);
                if (platform == 0 || (platform == 3 && (enc == 1 || enc == 10))) sub = u32(&t[r + 4]);
            }
            if (sub && sub + 16 <= size) {
                const size_t format = u16(&t[sub]);
                const size_t len = format < 8 ? u16(&t[sub + 2]) : u32(&t[sub + 4]);
                ok = sub + len <= size;
                // Format 4 points into itself, in some fonts past its end.
                const size_t segs = format == 4 ? u16(&t[sub + 6]) / 2 : 0;
                ok = ok && sub + 16 + segs * 8 <= size;
                for (size_t i = 0; ok && i < segs; ++i) {
                    const size_t end = sub + 14 + i * 2, first = end + 2 + segs * 2, at = first + segs * 4;
                    if (u16(&t[at]) && u16(&t[end]) >= u16(&t[first]))
                        ok = at + u16(&t[at]) + (u16(&t[end]) - u16(&t[first])) * 2 + 2 <= size;
                }
                if (ok) f.cmap.assign(t.begin() + sub, t.end());
            }
        }
    }
    fclose(fp);
}

bool cmapHas(const FallbackFont &f, uint32_t cp) {
    stbtt_fontinfo info{};      // the lookup reads only these two fields
    info.data = const_cast<uint8_t *>(f.cmap.data());
    info.index_map = 0;
    return stbtt_FindGlyphIndex(&info, (int)cp) != 0;
}

inline size_t be16(const uint8_t *p) { return (size_t)(p[0] << 8 | p[1]); }
inline size_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }
inline void putBe32(uint8_t *p, size_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

// A small font in memory in place of the whole file: its tables without the
// letters themselves, which addGlyph() then reads one by one. A single arrow
// (Karryn's Prison's skill list) read 3.2 MB from the card in one stop of
// about a second. Only fonts with TrueType outlines; false for any other.
bool g_fewGlyphs = true;
bool loadFewGlyphs(FallbackFont &f) {
    f.few = false;
    if (!g_fewGlyphs || f.wholeOnly || f.cmap.empty()) return false;
    f.wholeOnly = true;   // unless all of this works
    FILE *fp = fopen(f.path.c_str(), "rb");
    if (!fp) return false;
    auto get = [&](size_t at, uint8_t *to, size_t n) {
        return n && fseek(fp, (long)at, SEEK_SET) == 0 && fread(to, 1, n, fp) == n;
    };
    static const uint32_t kNames[] = {0x68656164u /* head */, 0x68686561u /* hhea */, 0x686D7478u /* hmtx */,
                                      0x6D617870u /* maxp */, 0x6C6F6361u /* loca */, 0x676C7966u /* glyf */};
    size_t at[6] = {}, size[6] = {};
    uint8_t b[16];
    size_t start = 0;
    bool ok = get(0, b, 16);
    if (ok && std::memcmp(b, "ttcf", 4) == 0) { start = be32(b + 12); ok = get(start, b, 12); }
    const size_t tables = ok ? be16(b + 4) : 0;
    for (size_t i = 0; i < tables && get(start + 12 + i * 16, b, 16); ++i)
        for (int k = 0; k < 6; ++k)
            if (be32(b) == kNames[k]) { at[k] = be32(b + 8); size[k] = be32(b + 12); }
    ok = size[0] >= 54 && size[1] >= 36 && size[2] && size[3] >= 6 && size[4] && size[5];
    for (int k = 0; k < 5; ++k) ok = ok && size[k] <= (1u << 20);
    std::vector<uint8_t> t[4];
    for (int k = 0; ok && k < 4; ++k) { t[k].resize(size[k]); ok = get(at[k], t[k].data(), size[k]); }
    if (ok) { f.loca.resize(size[4]); ok = get(at[4], f.loca.data(), size[4]); }
    fclose(fp);
    if (!ok) { std::vector<uint8_t>().swap(f.loca); return false; }
    f.longLoca = be16(&t[0][50]) != 0;
    f.glyfAt = at[5];
    f.glyfSize = size[5];
    const size_t glyphs = be16(&t[3][4]);
    if (f.loca.size() < (glyphs + 1) * (f.longLoca ? 4 : 2)) { std::vector<uint8_t>().swap(f.loca); return false; }
    t[0][50] = 0; t[0][51] = 1;                                   // ours is long

    std::vector<uint8_t> cmap = {0, 0, 0, 1, 0, 3, 0, 1, 0, 0, 0, 12};
    cmap.insert(cmap.end(), f.cmap.begin(), f.cmap.end());
    f.ttf.assign(12 + 7 * 16, 0);
    f.ttf[1] = 1; f.ttf[5] = 7;
    int n = 0;
    auto add = [&](uint32_t name, const std::vector<uint8_t> &data) {
        while (f.ttf.size() & 3) f.ttf.push_back(0);
        const size_t where = f.ttf.size();
        f.ttf.insert(f.ttf.end(), data.begin(), data.end());
        uint8_t *e = &f.ttf[12 + n++ * 16];
        putBe32(e, name); putBe32(e + 8, where); putBe32(e + 12, data.size());
        return where;
    };
    add(0x636D6170u, cmap);
    for (int k = 0; k < 4; ++k) add(kNames[k], t[k]);
    f.ownLoca = add(kNames[4], std::vector<uint8_t>((glyphs + 1) * 4, 0));
    // Letters start behind these: an empty one (no outline) and, as no letter
    // is at 0, the next letter's 0 never reads as "this one is empty".
    f.ownGlyf = add(kNames[5], std::vector<uint8_t>(16, 0));
    f.have.clear();
    f.few = true;
    f.wholeOnly = false;
    return true;
}

// Reads one letter (and the letters it is put together from) into f.ttf.
bool addGlyph(FallbackFont &f, FILE *fp, uint32_t glyph, int depth = 0) {
    if (!f.have.insert(glyph).second) return true;
    const size_t step = f.longLoca ? 4 : 2;
    if (depth > 5 || (glyph + 2) * step > f.loca.size()) return false;
    const uint8_t *l = &f.loca[glyph * step];
    const size_t from = f.longLoca ? be32(l) : be16(l) * 2, to = f.longLoca ? be32(l + 4) : be16(l + 2) * 2;
    size_t where = 4;                                             // the empty one
    if (to > from) {
        const size_t n = to - from;
        if (n < 10 || n > (1u << 20) || to > f.glyfSize) return false;
        while (f.ttf.size() & 3) f.ttf.push_back(0);
        const size_t end = f.ttf.size();
        where = end - f.ownGlyf;
        f.ttf.resize(end + n + 8, 0);                             // a little room behind, as in a file
        if (fseek(fp, (long)(f.glyfAt + from), SEEK_SET) != 0 || fread(&f.ttf[end], 1, n, fp) != n) return false;
        if (f.ttf[end] & 0x80) {                                  // put together from others
            for (size_t p = 10; ; ) {
                if (p + 4 > n) return false;
                const size_t flags = be16(&f.ttf[end + p]), part = be16(&f.ttf[end + p + 2]);
                if (!addGlyph(f, fp, (uint32_t)part, depth + 1)) return false;
                p += 4 + (flags & 1 ? 4 : 2) + (flags & 8 ? 2 : flags & 0x40 ? 4 : flags & 0x80 ? 8 : 0);
                if (!(flags & 0x20)) break;
            }
        }
    }
    putBe32(&f.ttf[f.ownLoca + glyph * 4], where);
    return true;
}

// Makes sure `cp` can be drawn from f. A text with many letters of this font
// is better served by the whole file.
bool needGlyph(FallbackFont &f, uint32_t cp) {
    const uint32_t glyph = (uint32_t)stbtt_FindGlyphIndex(&f.font, (int)cp);
    if (f.have.count(glyph)) return true;
    if (f.have.size() >= 48) return false;
    FILE *fp = fopen(f.path.c_str(), "rb");
    if (!fp) return false;
    const bool ok = addGlyph(f, fp, glyph) && stbtt_InitFont(&f.font, f.ttf.data(), 0);
    fclose(fp);
    return ok;
}

void evictFallbackBudgetLocked(const FallbackFont *keep) {
    size_t total = 0;
    for (const FallbackFont &f : g_fallbacks) total += f.ttf.size();
    while (total > kMaxFallbackTtfBytes) {
        FallbackFont *oldest = nullptr;
        for (FallbackFont &f : g_fallbacks) {
            if (&f == keep || f.ttf.empty()) continue;
            if (!oldest || f.lastUse < oldest->lastUse) oldest = &f;
        }
        if (!oldest) break;
        const size_t freed = oldest->ttf.size();
        std::vector<uint8_t>().swap(oldest->ttf);
        total -= freed;
        logCA("[font] fallback evicted (%u KB): %s\n",
              (unsigned)(freed >> 10), oldest->path.c_str());
    }
}

std::unordered_map<std::string, FontAtlas> g_fonts;
std::unordered_map<std::string, bool> g_fontLoaded;   // family -> loaded
std::unordered_map<std::string, std::string> g_declaredFonts;   // family -> file, read when first drawn
std::string g_fontFileByFamily;                       // "GameFont" -> ttf path
uint32_t g_fontCacheGen = 0;

// ---- pixel helpers --------------------------------------------------------

inline RGBA &px(dom::Canvas *c, int x, int y) {
    return c->pixels[(size_t)y * c->width + x];
}
inline const RGBA &px(const dom::Canvas *c, int x, int y) {
    return c->pixels[(size_t)y * c->width + x];
}

// Blend per CSS globalCompositeOperation. Values the engine actually uses:
// source-over, lighter, multiply, screen, difference, darken.
// Source RGB is premultiplied by source alpha before compositing, so
// transparent-white pixels (255,255,255,0) contribute nothing.
// n / a for n below 65536, without the Vita's division routine: 2^24 / a, rounded up.
static const struct Reciprocals {
    uint32_t of[256];
    Reciprocals() { of[0] = 0; for (uint32_t a = 1; a < 256; ++a) of[a] = ((1u << 24) + a - 1) / a; }
} kReciprocal;
static inline RGBA straightPixel(RGBA p) {
    if (!p.a) return {0, 0, 0, 0};
    if (p.a == 255) return p;
    const uint64_t inv = kReciprocal.of[p.a];
    const unsigned half = p.a / 2;
    p.r = std::min(255u, (unsigned)((unsigned(p.r) * 255 + half) * inv >> 24));
    p.g = std::min(255u, (unsigned)((unsigned(p.g) * 255 + half) * inv >> 24));
    p.b = std::min(255u, (unsigned)((unsigned(p.b) * 255 + half) * inv >> 24));
    return p;
}
static inline RGBA premultipliedPixel(RGBA p) {
    p.r = (unsigned(p.r) * p.a + 127) / 255;
    p.g = (unsigned(p.g) * p.a + 127) / 255;
    p.b = (unsigned(p.b) * p.a + 127) / 255;
    return p;
}

// The light of a lamp is multiplied by its shadow in a texture that is empty
// around the lamp. A canvas shows the source there, white: every lamp was a
// white square and the map as bright as without the plugin (#130).
static bool g_webglMultiply = true;
static inline dom::Gco cpuGco(const dom::Canvas *c) {
    return c->webglMultiply && c->state.gco == dom::Gco::MULTIPLY ? dom::Gco::MULTIPLY_WEBGL : c->state.gco;
}

static inline void blendPixel(RGBA &dst, const RGBA &src, dom::Gco op) {
    float sa = src.a / 255.f;
    switch (op) {
    case dom::Gco::COPY:
        dst = premultipliedPixel(src);
        break;
    case dom::Gco::SOURCE_ATOP: {
        const float da = dst.a / 255.f;
        dst.r = src.r * sa * da + dst.r * (1 - sa);
        dst.g = src.g * sa * da + dst.g * (1 - sa);
        dst.b = src.b * sa * da + dst.b * (1 - sa);
        // Porter-Duff source-atop preserves destination alpha.
        break;
    }
    case dom::Gco::DESTINATION_IN:
        dst.r = uint8_t(dst.r * sa);
        dst.g = uint8_t(dst.g * sa);
        dst.b = uint8_t(dst.b * sa);
        dst.a = uint8_t(dst.a * sa);
        break;
    // Pixi tints a sprite with fill, multiply, then destination-atop, which
    // gives the picture its own shape back (#70). As with destination-in, only
    // the drawn area changes; a browser also clears what lies outside it.
    case dom::Gco::SOURCE_IN:
    case dom::Gco::DESTINATION_OUT:
    case dom::Gco::DESTINATION_OVER:
    case dom::Gco::DESTINATION_ATOP: {
        const float da = dst.a / 255.f;
        const float fs = sa * (op == dom::Gco::SOURCE_IN ? da
                               : op == dom::Gco::DESTINATION_OUT ? 0.f : 1.f - da);
        const float fd = op == dom::Gco::SOURCE_IN ? 0.f
                         : op == dom::Gco::DESTINATION_OUT ? 1.f - sa
                         : op == dom::Gco::DESTINATION_OVER ? 1.f : sa;
        dst.r = uint8_t(std::min(255.f, src.r * fs + dst.r * fd + 0.5f));
        dst.g = uint8_t(std::min(255.f, src.g * fs + dst.g * fd + 0.5f));
        dst.b = uint8_t(std::min(255.f, src.b * fs + dst.b * fd + 0.5f));
        dst.a = uint8_t(std::min(255.f, 255.f * fs + dst.a * fd + 0.5f));
        break;
    }
    case dom::Gco::LIGHTER:
        dst.r = std::min(255.f, dst.r + src.r * sa);
        dst.g = std::min(255.f, dst.g + src.g * sa);
        dst.b = std::min(255.f, dst.b + src.b * sa);
        dst.a = std::min(255.f, dst.a + (float)src.a);
        break;
    case dom::Gco::SUBTRACT:
        dst.r = std::max(0.f, dst.r - src.r * sa);
        dst.g = std::max(0.f, dst.g - src.g * sa);
        dst.b = std::max(0.f, dst.b - src.b * sa);
        dst.a = std::min(255.f, dst.a + (float)src.a);
        break;
    case dom::Gco::MULTIPLY_WEBGL: {
        // blendFunc(DST_COLOR, ONE_MINUS_SRC_ALPHA), alpha (ONE, ONE_MINUS_SRC_ALPHA),
        // as the GPU path of the Vita does every multiply. Rounded down like the
        // one below; the little added keeps white times d at d.
        auto times = [sa](uint8_t d, uint8_t c) { return uint8_t(d * (c * sa / 255.f + 1.f - sa) + 0.002f); };
        dst.r = times(dst.r, src.r);
        dst.g = times(dst.g, src.g);
        dst.b = times(dst.b, src.b);
        dst.a = uint8_t(std::min(255.f, src.a + dst.a * (1.f - sa) + 0.002f));
        break;
    }
    case dom::Gco::MULTIPLY:
    case dom::Gco::SCREEN:
    case dom::Gco::DIFFERENCE:
    case dom::Gco::DARKEN: {
        // CSS blend modes are blended in the overlap, then composited with
        // source-over. c->pixels keeps premultiplied RGB, while src is straight
        // RGBA. The old implementation assumed an opaque backdrop, which made
        // multiply-on-transparent turn the first source black. Pixi's canvas
        // capability probe therefore failed and downgraded MULTIPLY to
        // source-over, exposing TerraxLighting's raw black/white light mask.
        const float da = dst.a / 255.f;
        const float cbR = da > 0.f ? dst.r / da : 0.f;
        const float cbG = da > 0.f ? dst.g / da : 0.f;
        const float cbB = da > 0.f ? dst.b / da : 0.f;
        auto blended = [&](float cb, float cs) {
            switch (op) {
            case dom::Gco::MULTIPLY:   return cb * cs / 255.f;
            case dom::Gco::SCREEN:     return 255.f - (255.f - cb) * (255.f - cs) / 255.f;
            case dom::Gco::DIFFERENCE: return std::fabs(cb - cs);
            case dom::Gco::DARKEN:     return std::min(cb, cs);
            default:                    return cs;
            }
        };
        auto composite = [&](float dstPremul, float cb, float cs) {
            const float overlap = blended(cb, cs);
            return cs * sa * (1.f - da) +
                   dstPremul * (1.f - sa) +
                   overlap * sa * da;
        };
        dst.r = uint8_t(std::max(0.f, std::min(255.f, composite(dst.r, cbR, src.r))));
        dst.g = uint8_t(std::max(0.f, std::min(255.f, composite(dst.g, cbG, src.g))));
        dst.b = uint8_t(std::max(0.f, std::min(255.f, composite(dst.b, cbB, src.b))));
        dst.a = uint8_t(std::min(255.f, src.a + dst.a * (1.f - sa)));
        break;
    }
    case dom::Gco::SATURATION: {
        // CSS Compositing Level 1 'saturation': B(Cb, Cs) = SetLum(SetSat(Cb, Sat(Cs)), Lum(Cb)).
        // For MV ToneSprite (achromatic source like #fff), Sat(Cs) == 0 so B(Cb, Cs) == Lum(Cb).
        const float da = dst.a / 255.f;
        const float cbR = da > 0.f ? dst.r / da : 0.f;
        const float cbG = da > 0.f ? dst.g / da : 0.f;
        const float cbB = da > 0.f ? dst.b / da : 0.f;
        const float sMax = std::max(src.r, std::max(src.g, src.b));
        const float sMin = std::min(src.r, std::min(src.g, src.b));
        const float satS = sMax - sMin;
        float ovR, ovG, ovB;
        if (satS <= 0.5f) {
            const float lum = 0.30f * cbR + 0.59f * cbG + 0.11f * cbB;
            ovR = ovG = ovB = lum;
        } else {
            const float bMax = std::max(cbR, std::max(cbG, cbB));
            const float bMin = std::min(cbR, std::min(cbG, cbB));
            const float satB = bMax - bMin;
            const float lumB = 0.30f * cbR + 0.59f * cbG + 0.11f * cbB;
            if (satB <= 0.5f) {
                ovR = ovG = ovB = lumB;
            } else {
                const float k = satS / satB;
                ovR = (cbR - bMin) * k;
                ovG = (cbG - bMin) * k;
                ovB = (cbB - bMin) * k;
                const float d = lumB - (0.30f * ovR + 0.59f * ovG + 0.11f * ovB);
                ovR += d; ovG += d; ovB += d;
                const float mn = std::min(ovR, std::min(ovG, ovB));
                const float mx = std::max(ovR, std::max(ovG, ovB));
                if (mn < 0.f && lumB > mn) {
                    const float t = lumB / (lumB - mn);
                    ovR = lumB + (ovR - lumB) * t;
                    ovG = lumB + (ovG - lumB) * t;
                    ovB = lumB + (ovB - lumB) * t;
                }
                if (mx > 255.f && mx > lumB) {
                    const float t = (255.f - lumB) / (mx - lumB);
                    ovR = lumB + (ovR - lumB) * t;
                    ovG = lumB + (ovG - lumB) * t;
                    ovB = lumB + (ovB - lumB) * t;
                }
            }
        }
        auto comp = [&](float dstPremul, float ov, float cs) {
            return cs * sa * (1.f - da) + dstPremul * (1.f - sa) + ov * sa * da;
        };
        dst.r = uint8_t(std::max(0.f, std::min(255.f, comp(dst.r, ovR, src.r))));
        dst.g = uint8_t(std::max(0.f, std::min(255.f, comp(dst.g, ovG, src.g))));
        dst.b = uint8_t(std::max(0.f, std::min(255.f, comp(dst.b, ovB, src.b))));
        dst.a = uint8_t(std::min(255.f, src.a + dst.a * (1.f - sa)));
        break;
    }
    default: // SOURCE_OVER and everything unrecognized
        dst.r = src.r * sa + dst.r * (1 - sa);
        dst.g = src.g * sa + dst.g * (1 - sa);
        dst.b = src.b * sa + dst.b * (1 - sa);
        dst.a = src.a + dst.a * (1 - sa);
        break;
    }
}

// The colour of a gradient at t (clamped to 0..1).
static RGBA gradientColorAt(const CanvasStyle &s, float t) {
    t = std::max(0.f, std::min(1.f, t));

    if (s.gradientStops.empty()) {
        return {uint8_t(s.gradR0 + (s.gradR1 - s.gradR0) * t),
                uint8_t(s.gradG0 + (s.gradG1 - s.gradG0) * t),
                uint8_t(s.gradB0 + (s.gradB1 - s.gradB0) * t),
                uint8_t(s.gradA0 + (s.gradA1 - s.gradA0) * t)};
    }
    if (s.gradientStops.size() == 1 || t <= s.gradientStops.front().offset)
        return s.gradientStops.front().color;
    if (t >= s.gradientStops.back().offset)
        return s.gradientStops.back().color;

    for (size_t i = 1; i < s.gradientStops.size(); ++i) {
        const dom::GradientStop &right = s.gradientStops[i];
        if (t > right.offset) continue;
        const dom::GradientStop &left = s.gradientStops[i - 1];
        const float span = right.offset - left.offset;
        const float local = span <= 1e-6f ? 1.0f : (t - left.offset) / span;
        return {
            uint8_t(left.color.r + (right.color.r - left.color.r) * local),
            uint8_t(left.color.g + (right.color.g - left.color.g) * local),
            uint8_t(left.color.b + (right.color.b - left.color.b) * local),
            uint8_t(left.color.a + (right.color.a - left.color.a) * local)
        };
    }
    return s.gradientStops.back().color;
}

RGBA fillColorAt(dom::Canvas *c, int x, int y) {
    const CanvasStyle &s = c->state;
    if (s.hasPatternFill && s.patternCanvas &&
        s.patternCanvas->width > 0 && s.patternCanvas->height > 0 &&
        !s.patternCanvas->pixels.empty()) {
        auto wrap = [](int value, int size) {
            int m = value % size;
            return m < 0 ? m + size : m;
        };
        int px2 = x, py2 = y;
        if (s.patternRepeatX) px2 = wrap(px2, s.patternCanvas->width);
        if (s.patternRepeatY) py2 = wrap(py2, s.patternCanvas->height);
        if (px2 < 0 || py2 < 0 ||
            px2 >= s.patternCanvas->width || py2 >= s.patternCanvas->height)
            return {0, 0, 0, 0};
        // Canvas pixels are premultiplied; a fill colour, like every blendPixel
        // source, is straight.
        return straightPixel(s.patternCanvas->pixels[
            (size_t)py2 * s.patternCanvas->width + px2]);
    }
    if (!s.hasGradientFill)
        return {s.fillR, s.fillG, s.fillB, s.fillA};

    float t = 0.0f;
    if (s.isRadial) {
        float dx = x - s.gx0, dy = y - s.gy0;
        float dist = sqrtf(dx * dx + dy * dy);
        const float denom = s.gradRadius1 - s.gradRadius0;
        t = fabsf(denom) < 1e-6f ? 0.0f : (dist - s.gradRadius0) / denom;
    } else if (s.gradientVertical) {
        t = s.gy1 == s.gy0 ? 0.0f : (y - s.gy0) / (s.gy1 - s.gy0);
    } else {
        t = s.gx1 == s.gx0 ? 0.0f : (x - s.gx0) / (s.gx1 - s.gx0);
    }
    return gradientColorAt(s, t);
}

bool insideClip(dom::Canvas *c, int x, int y) {
    const CanvasStyle &s = c->state;
    if (!s.clipping) return true;
    return x >= s.clipX && y >= s.clipY && x < s.clipX + s.clipW && y < s.clipY + s.clipH;
}


} // namespace

static Backend *g_backend = nullptr;
static Stats g_stats;

const Stats &stats() { return g_stats; }
void resetStats() { g_stats = {}; }

void setBackend(Backend *backend) { g_backend = backend; }
Backend *backend() { return g_backend; }

static void (*g_readbackObserver)(int, int, double, bool) = nullptr;
void setReadbackObserver(void (*fn)(int, int, double, bool)) { g_readbackObserver = fn; }
static double readbackNowMs() {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

static inline void syncBeforeCpuMutation(dom::Canvas *c) {
#ifdef CANVAS2D_QUEUED_DRAWS
    if (c && c->queuedFrame > vita_render_thread::drawsDoneFrame())
        vita_render_thread::waitDrawsDone(c->queuedFrame);
#else
    (void)c;
#endif
}

// Skipped repaints (canvas2d_repaint.inc). settleRepaint() goes first in every
// function that draws on or reads a canvas. Those run on the main thread; the
// render thread shows canvases that finishRepaints() settled before.
static void settleRepaint();
static void forgetRepaint(dom::Canvas *c);
static void forgetRedrawn(dom::Canvas *c);
static void noteReadBack(dom::Canvas *c);

static inline bool loadBlank(const dom::Canvas *c) {
    return c && __atomic_load_n(&c->blank, __ATOMIC_RELAXED);
}
static inline void storeBlank(dom::Canvas *c, bool v) {
    if (c) __atomic_store_n(&c->blank, v, __ATOMIC_RELAXED);
}

static bool tryAllocPixels(dom::Canvas *c, size_t count, bool zero) {
    if (!c || count == 0) return false;
    // Refuse absurd sizes (> 1 GB = 256M pixels) before attempting allocation.
    if (count > (256ull << 20)) {
        std::vector<RGBA>().swap(c->pixels);
        return false;
    }
    try {
        if (zero) c->pixels.assign(count, RGBA{0, 0, 0, 0});
        else if (c->pixels.size() != count) c->pixels.resize(count);
        return c->pixels.size() >= count;
    } catch (const std::bad_alloc &) {
        std::vector<RGBA>().swap(c->pixels);
        return false;
    }
}

bool syncToCpu(dom::Canvas *c) {
    if (!c || c->width <= 0 || c->height <= 0) return false;
    settleRepaint();
    syncBeforeCpuMutation(c);
    const double rbStart = g_readbackObserver ? readbackNowMs() : 0;
    bool readBack = false;
    if (g_backend && g_backend->syncToCpu(c)) {
        readBack = true;
        g_stats.fullReadbacks++;
        g_stats.readbackPixels += (uint64_t)c->width * c->height;
        if (g_readbackObserver) g_readbackObserver(c->width, c->height, readbackNowMs() - rbStart, true);
    }
    const size_t count = (size_t)c->width * (size_t)c->height;
    // The GPU readback can fail (texture freed by the canvas lifecycle) and
    // freeCanvas() or lazy creation releases the vector; guarantee a valid
    // backing store or return false on OOM so callers never dereference empty pixels.
    if (c->pixels.size() < count) {
        if (!tryAllocPixels(c, count, true)) return false;
        c->dirty = true;
        forgetRepaint(c);
    }
    if (readBack) noteReadBack(c);
    return true;
}

// Also called by the render thread, while the main thread draws the next frame:
// it must not touch anything of canvas2d's own.
uint32_t nativeTexture(dom::Canvas *c) {
    return g_backend ? g_backend->nativeTexture(c) : 0;
}
float nativeTextureScale(dom::Canvas *c) {
    return g_backend ? g_backend->textureScale(c) : 1.f;
}

static bool g_lazyBlankAll = false;
void setLazyBlankAll(bool on) { g_lazyBlankAll = on; }
bool lazyBlankAll() { return g_lazyBlankAll; }

static inline bool isLazyBlank(const dom::Canvas *c) {
    return c && loadBlank(c) && c->pixels.empty() && !c->gpuTargetDirty;
}

static inline bool transparentSrcIsNoop(dom::Gco gco) {
    switch (gco) {
    case dom::Gco::SOURCE_OVER: case dom::Gco::LIGHTER: case dom::Gco::MULTIPLY:
    case dom::Gco::SCREEN: case dom::Gco::DIFFERENCE: case dom::Gco::DARKEN:
    case dom::Gco::SOURCE_ATOP: case dom::Gco::SUBTRACT:
    case dom::Gco::DESTINATION_OUT: case dom::Gco::DESTINATION_OVER:
        return true;
    default:
        return false;
    }
}

static inline void cpuModified(dom::Canvas *c) {
    storeBlank(c, false);
    c->coverage.reset();
    c->dirty = true;
    if (g_backend) g_backend->cpuModified(c);
}

void init() {}
void shutdown() {}

void createCanvas(dom::Canvas *c, int width, int height) {
    width = std::max(1, width);
    height = std::max(1, height);
    if (c->width == width && c->height == height) {
        if (isLazyBlank(c)) return;
        if (!loadBlank(c) && !c->pixels.empty()) return;
    }
    forgetRepaint(c);
    syncBeforeCpuMutation(c);
    c->coverage.reset();
    c->width = width;
    c->height = height;
    const size_t count = (size_t)c->width * c->height;
    // Defer CPU pixel allocation on blank canvases so hidden/offscreen windows
    // and intermediate width/height resizes avoid malloc + memset until first
    // real draw. syncToCpu() allocates the zeroed buffer on demand.
    const bool lazy = g_lazyBlankAll ||
        (g_backend && count * sizeof(RGBA) >= (256u << 10) && g_backend->lazyBlankCanvases());
    if (lazy) {
        std::vector<RGBA>().swap(c->pixels);
        storeBlank(c, true);
    } else {
        // A resize discards the old contents. Release an undersized buffer before
        // growing so allocation does not require both complete canvases at once.
        if (count > c->pixels.capacity()) {
            std::vector<RGBA>().swap(c->pixels);
        }
        storeBlank(c, !tryAllocPixels(c, count, true));
    }
    c->dirty = true;
    if (g_backend) g_backend->canvasCreated(c);
}

void resizeCanvas(dom::Canvas *c, int width, int height) {
    width = std::max(1, width);
    height = std::max(1, height);
    c->state = dom::CanvasStyle{};
    c->stack.clear();
    if (c->width == width && c->height == height) {
        // Reset an existing GPU target in place. Rebuilding a CPU backing here
        // would upload a full transparent image and rename its texture storage.
        clearRect(c, 0, 0, width, height);
    } else {
        createCanvas(c, width, height);
    }
}

void freeCanvas(dom::Canvas *c) {
    forgetRepaint(c);
    syncBeforeCpuMutation(c);
    apng::forget(c);
    if (g_backend) g_backend->canvasFreed(c);
    forgetRedrawn(c);
    c->pixels.clear();
    c->pixels.shrink_to_fit();
}

void setDirty(dom::Canvas *c) {
    settleRepaint();
    forgetRepaint(c);
    cpuModified(c);
}
bool isDirty(const dom::Canvas *c) { return c->dirty; }

namespace {
// Adds the time of the enclosing scope to one Stats field.
struct ScopeUs {
    uint64_t &sink;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    explicit ScopeUs(uint64_t &s) : sink(s) {}
    ~ScopeUs() {
        sink += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    }
};
}

// Shadows and filters (canvas2d_effects.inc). Each draw call checks
// effects::active() first; the effects version draws the same call into a
// scratch canvas, filters it, adds the shadow and composites the result.
namespace effects {
bool active(const dom::CanvasStyle &s);
bool fillRect(dom::Canvas *c, int x, int y, int w, int h);
bool drawImage(dom::Canvas *dst, const dom::Canvas *src,
               int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh);
bool text(dom::Canvas *c, const std::string &text, float x, float y, float maxWidth, bool stroke);
bool fillPath(dom::Canvas *c, bool evenOdd);
bool strokePath(dom::Canvas *c);
}

// The one colour of a small repeating pattern, when it has only one. Pixi
// fills this way without meaning a pattern: its canvas Graphics fill with a
// 16x16 tinted white square (the black backdrop of every MZ map), and a map
// without a parallax tiles an empty 1x1 bitmap over the whole screen.
static bool plainPattern(const CanvasStyle &s, RGBA &colour) {
    const dom::Canvas *p = s.patternCanvas;
    if (!s.hasPatternFill || !p || !s.patternRepeatX || !s.patternRepeatY ||
        p->isTiledGpu || p->gpuTargetDirty) return false;
    const size_t n = (size_t)p->width * p->height;
    if (n == 0 || n > 1024) return false;
    if (isLazyBlank(p)) {
        colour = RGBA{0, 0, 0, 0};
        return true;
    }
    if (p->pixels.size() < n) return false;
    colour = p->pixels[0];
    return std::all_of(p->pixels.begin(), p->pixels.begin() + n, [&](const RGBA &q) {
        return std::memcmp(&q, &colour, sizeof q) == 0;
    });
}

#include "canvas2d_radial.inc"
#include "canvas2d_repaint.inc"

static void settleRepaint() {
    if (!repaint::g_unsettled.load(std::memory_order_relaxed)) return;
#ifdef CANVAS2D_QUEUED_DRAWS
    if (vita_render_thread::isRenderThread()) return;   // the repaint is the main thread's
#endif
    repaint::settle();
}
void finishRepaints() { settleRepaint(); }
static void forgetRepaint(dom::Canvas *c) { repaint::forget(c); }

void fillRect(dom::Canvas *c, int x, int y, int w, int h) {
    RGBA plain;
    // A see-through colour changes no pixel: do not give a blank canvas its
    // memory for it (previews and frames filled with "transparent").
    if (c->state.gco == dom::Gco::SOURCE_OVER && c->state.fillA == 0 &&
        !c->state.hasPatternFill && !c->state.hasGradientFill) return;
    if (c->state.gco == dom::Gco::SOURCE_OVER && plainPattern(c->state, plain)) {
        CanvasStyle &s = c->state;
        // Nothing to add: no full-screen draw that changes no pixel.
        if (plain.r == 0 && plain.g == 0 && plain.b == 0 && plain.a == 0) return;
        // An opaque colour is a plain fill, which the GPU can do as a clear.
        if (plain.a == 255 && s.globalAlpha >= 1.f) {
            const RGBA fill = {s.fillR, s.fillG, s.fillB, s.fillA};
            const bool gradient = s.hasGradientFill;
            s.hasPatternFill = s.hasGradientFill = false;
            s.fillR = plain.r; s.fillG = plain.g; s.fillB = plain.b; s.fillA = 255;
            fillRect(c, x, y, w, h);
            s.hasPatternFill = true; s.hasGradientFill = gradient;
            s.fillR = fill.r; s.fillG = fill.g; s.fillB = fill.b; s.fillA = fill.a;
            return;
        }
    }
    if (effects::active(c->state)) {
        settleRepaint();
        if (effects::fillRect(c, x, y, w, h)) return;
    }
    if (repaint::skip(c, x, y, w, h)) return;
    ScopeUs timer(g_stats.fillRectUs);
    g_stats.fillRectCalls++;
    const CanvasStyle &s = c->state;

    c->version++;
    if (g_backend && g_backend->fillRect(c, x, y, w, h)) {
        g_stats.gpuFillRect++;
        storeBlank(c, false);
        c->dirty = true;
        return;
    }
    if (!syncToCpu(c)) return;
    repaint::note(c, x, y, w, h);
    if (s.hasPatternFill && s.patternCanvas && !syncToCpu(s.patternCanvas)) return;

    // Radial-gradient fills (TerraxLighting lightmask): precompute a radial
    // color profile indexed by squared distance once per fill, and cache the
    // whole result while the parameters stay identical (the plugin redraws
    // the same mask every frame). Any other draw to this canvas invalidates.
    if (radialFill(c, x, y, w, h)) {
        cpuModified(c);
        return;
    }
    if (s.hasGradientFill && s.isRadial && !s.hasTransform) {
        int x0 = std::max(0, x), y0 = std::max(0, y);
        int x1 = std::min(c->width, x + w), y1 = std::min(c->height, y + h);
        for (int j = y0; j < y1; j++) {
            for (int i = x0; i < x1; i++) {
                if (!insideClip(c, i, j)) continue;
                RGBA col = fillColorAt(c, i, j);
                col.a = uint8_t(col.a * s.globalAlpha);
                blendPixel(px(c, i, j), col, cpuGco(c));
            }
        }
        cpuModified(c);
        return;
    }

    const bool axisAligned = !s.hasTransform ||
                             (s.m01 == 0.f && s.m10 == 0.f && s.m00 > 0.f && s.m11 > 0.f);
    if (axisAligned) {
        const float dx0f = s.hasTransform ? (s.m00 * x + s.m02) : (float)x;
        const float dy0f = s.hasTransform ? (s.m11 * y + s.m12) : (float)y;
        const float dx1f = s.hasTransform ? (s.m00 * (x + w) + s.m02) : (float)(x + w);
        const float dy1f = s.hasTransform ? (s.m11 * (y + h) + s.m12) : (float)(y + h);
        int x0 = std::max(0, (int)std::floor(dx0f)), y0 = std::max(0, (int)std::floor(dy0f));
        int x1 = std::min(c->width, (int)std::ceil(dx1f)), y1 = std::min(c->height, (int)std::ceil(dy1f));
        if (s.clipping) {
            x0 = std::max(x0, (int)std::ceil(s.clipX));
            x1 = std::min(x1, (int)std::ceil(s.clipX + s.clipW));
            y0 = std::max(y0, (int)std::ceil(s.clipY));
            y1 = std::min(y1, (int)std::ceil(s.clipY + s.clipH));
        }
        if (x0 >= x1 || y0 >= y1) {
            cpuModified(c);
            return;
        }
        const int span = x1 - x0;
        auto mul255 = [](uint32_t a, uint32_t b) -> uint32_t {
            const uint32_t t = a * b + 128u;
            return (t + (t >> 8)) >> 8;
        };
        // Fast path: axis-aligned solid SOURCE_OVER fill (any alpha, with or
        // without clip/translate/scale). Replaces per-pixel float fillColorAt/blendPixel.
        if (!s.hasGradientFill && !s.hasPatternFill && s.gco == dom::Gco::SOURCE_OVER) {
            const uint32_t sa = (uint32_t)std::min(255, std::max(0, (int)std::lround(s.fillA * s.globalAlpha)));
            if (sa == 0u) {
                cpuModified(c);
                return;
            }
            if (sa == 255u) {
                const RGBA col = {s.fillR, s.fillG, s.fillB, 255};
                for (int j = y0; j < y1; j++)
                    std::fill_n(&px(c, x0, j), span, col);
                cpuModified(c);
                return;
            }
            const uint32_t sr = mul255(s.fillR, sa);
            const uint32_t sg = mul255(s.fillG, sa);
            const uint32_t sb = mul255(s.fillB, sa);
            const uint32_t invSa = 255u - sa;
            const RGBA premulCol{(uint8_t)sr, (uint8_t)sg, (uint8_t)sb, (uint8_t)sa};
            for (int j = y0; j < y1; j++) {
                RGBA *row = &px(c, x0, j);
                for (int i = 0; i < span; i++) {
                    RGBA &d = row[i];
                    if (d.a == 0u) {
                        d = premulCol;
                    } else {
                        const uint32_t r = sr + mul255(d.r, invSa);
                        const uint32_t g = sg + mul255(d.g, invSa);
                        const uint32_t b = sb + mul255(d.b, invSa);
                        const uint32_t a = sa + mul255(d.a, invSa);
                        d.r = (uint8_t)(r > 255u ? 255u : r);
                        d.g = (uint8_t)(g > 255u ? 255u : g);
                        d.b = (uint8_t)(b > 255u ? 255u : b);
                        d.a = (uint8_t)(a > 255u ? 255u : a);
                    }
                }
            }
            cpuModified(c);
            return;
        }
        // Fast path: non-transformed axis-aligned linear gradient SOURCE_OVER fill
        // (MV/MZ Bitmap.gradientFillRect gauges, window headers, Window_Gab banners).
        if (!s.hasTransform && s.hasGradientFill && !s.isRadial && !s.hasPatternFill && s.gco == dom::Gco::SOURCE_OVER) {
            const float ga = std::max(0.f, std::min(1.f, s.globalAlpha));
            if (s.gradientVertical) {
                for (int j = y0; j < y1; j++) {
                    RGBA col = fillColorAt(c, x0, j);
                    const uint32_t sa = (uint32_t)std::min(255, std::max(0, (int)std::lround(col.a * ga)));
                    if (sa == 0u) continue;
                    RGBA *row = &px(c, x0, j);
                    if (sa == 255u) {
                        std::fill_n(row, span, RGBA{col.r, col.g, col.b, 255});
                        continue;
                    }
                    const uint32_t sr = mul255(col.r, sa);
                    const uint32_t sg = mul255(col.g, sa);
                    const uint32_t sb = mul255(col.b, sa);
                    const uint32_t invSa = 255u - sa;
                    const RGBA premulCol{(uint8_t)sr, (uint8_t)sg, (uint8_t)sb, (uint8_t)sa};
                    for (int i = 0; i < span; i++) {
                        RGBA &d = row[i];
                        if (d.a == 0u) {
                            d = premulCol;
                        } else {
                            const uint32_t r = sr + mul255(d.r, invSa);
                            const uint32_t g = sg + mul255(d.g, invSa);
                            const uint32_t b = sb + mul255(d.b, invSa);
                            const uint32_t a = sa + mul255(d.a, invSa);
                            d.r = (uint8_t)(r > 255u ? 255u : r);
                            d.g = (uint8_t)(g > 255u ? 255u : g);
                            d.b = (uint8_t)(b > 255u ? 255u : b);
                            d.a = (uint8_t)(a > 255u ? 255u : a);
                        }
                    }
                }
            } else {
                static std::vector<RGBA> gradRow;
                gradRow.resize((size_t)span);
                bool allOpaque = true;
                for (int i = 0; i < span; i++) {
                    RGBA col = fillColorAt(c, x0 + i, y0);
                    const uint32_t sa = (uint32_t)std::min(255, std::max(0, (int)std::lround(col.a * ga)));
                    if (sa < 255u) allOpaque = false;
                    gradRow[(size_t)i] = {(uint8_t)mul255(col.r, sa), (uint8_t)mul255(col.g, sa),
                                          (uint8_t)mul255(col.b, sa), (uint8_t)sa};
                }
                if (allOpaque) {
                    for (int j = y0; j < y1; j++)
                        std::memcpy(&px(c, x0, j), gradRow.data(), (size_t)span * sizeof(RGBA));
                } else {
                    for (int j = y0; j < y1; j++) {
                        RGBA *row = &px(c, x0, j);
                        for (int i = 0; i < span; i++) {
                            const RGBA gp = gradRow[(size_t)i];
                            if (gp.a == 0u) continue;
                            if (gp.a == 255u) { row[i] = gp; continue; }
                            RGBA &d = row[i];
                            if (d.a == 0u) { d = gp; continue; }
                            const uint32_t invSa = 255u - gp.a;
                            const uint32_t r = gp.r + mul255(d.r, invSa);
                            const uint32_t g = gp.g + mul255(d.g, invSa);
                            const uint32_t b = gp.b + mul255(d.b, invSa);
                            const uint32_t a = gp.a + mul255(d.a, invSa);
                            d.r = (uint8_t)(r > 255u ? 255u : r);
                            d.g = (uint8_t)(g > 255u ? 255u : g);
                            d.b = (uint8_t)(b > 255u ? 255u : b);
                            d.a = (uint8_t)(a > 255u ? 255u : a);
                        }
                    }
                }
            }
            cpuModified(c);
            return;
        }
        // Fast division-free integer SOURCE_ATOP / LIGHTER / DIFFERENCE solid fills
        // (MV Sprite._executeTint battle flashes and enemy tone effects on Cortex-A9).
        if (!s.hasGradientFill && !s.hasPatternFill && !s.clipping &&
            (s.gco == dom::Gco::SOURCE_ATOP || s.gco == dom::Gco::LIGHTER || s.gco == dom::Gco::DIFFERENCE)) {
            const uint32_t sa = (uint32_t)std::min(255, std::max(0, (int)std::lround(s.fillA * s.globalAlpha)));
            if (x1 > x0 && y1 > y0 && sa > 0) {
                if (s.gco == dom::Gco::SOURCE_ATOP) {
                    const uint32_t invSa = 255u - sa;
                    const uint32_t fr = s.fillR, fg = s.fillG, fb = s.fillB;
                    for (int j = y0; j < y1; j++) {
                        RGBA *row = &px(c, 0, j);
                        for (int i = x0; i < x1; i++) {
                            RGBA &d = row[i];
                            const uint32_t da = d.a;
                            if (da == 0) continue;
                            const uint32_t sdaRaw = sa * da + 128u;
                            const uint32_t sda = (sdaRaw + (sdaRaw >> 8)) >> 8;
                            const uint32_t vr = fr * sda + (uint32_t)d.r * invSa + 128u;
                            const uint32_t vg = fg * sda + (uint32_t)d.g * invSa + 128u;
                            const uint32_t vb = fb * sda + (uint32_t)d.b * invSa + 128u;
                            d.r = (uint8_t)((vr + (vr >> 8)) >> 8);
                            d.g = (uint8_t)((vg + (vg >> 8)) >> 8);
                            d.b = (uint8_t)((vb + (vb >> 8)) >> 8);
                        }
                    }
                } else if (s.gco == dom::Gco::LIGHTER) {
                    const uint32_t ar = (s.fillR * sa + 128u + ((s.fillR * sa + 128u) >> 8)) >> 8;
                    const uint32_t ag = (s.fillG * sa + 128u + ((s.fillG * sa + 128u) >> 8)) >> 8;
                    const uint32_t ab = (s.fillB * sa + 128u + ((s.fillB * sa + 128u) >> 8)) >> 8;
                    const RGBA add{(uint8_t)ar, (uint8_t)ag, (uint8_t)ab, (uint8_t)sa};
                    for (int j = y0; j < y1; j++)
                        addSaturated(&px(c, x0, j), add, x1 - x0);
                } else if (s.gco == dom::Gco::DIFFERENCE && sa == 255u &&
                           s.fillR == 255u && s.fillG == 255u && s.fillB == 255u) {
                    // Common MV tone-negative inversion: difference with opaque white.
                    for (int j = y0; j < y1; j++) {
                        RGBA *row = &px(c, 0, j);
                        for (int i = x0; i < x1; i++) {
                            RGBA &d = row[i];
                            d.r = (uint8_t)(d.a - d.r);
                            d.g = (uint8_t)(d.a - d.g);
                            d.b = (uint8_t)(d.a - d.b);
                            d.a = 255u;
                        }
                    }
                } else {
                    for (int j = y0; j < y1; j++) {
                        for (int i = x0; i < x1; i++) {
                            RGBA col{s.fillR, s.fillG, s.fillB, (uint8_t)sa};
                            blendPixel(px(c, i, j), col, cpuGco(c));
                        }
                    }
                }
            }
            cpuModified(c);
            return;
        }
        if (!s.hasTransform) {
            // no transform: iterate the (pre-clipped) rect directly
            for (int j = y0; j < y1; j++) {
                for (int i = x0; i < x1; i++) {
                    if (!insideClip(c, i, j)) continue;
                    RGBA col = fillColorAt(c, i, j);
                    col.a = uint8_t(col.a * s.globalAlpha);
                    blendPixel(px(c, i, j), col, cpuGco(c));
                }
            }
            cpuModified(c);
            return;
        }
    }

    // transformed: compute device-space AABB of the 4 corners, then
    // iterate only those device pixels (huge off-screen fills become cheap)
    float cx[4] = {
        s.m00 * x        + s.m10 * y        + s.m02,
        s.m00 * (x + w)  + s.m10 * y        + s.m02,
        s.m00 * x        + s.m10 * (y + h)  + s.m02,
        s.m00 * (x + w)  + s.m10 * (y + h)  + s.m02,
    };
    float cy[4] = {
        s.m01 * x        + s.m11 * y        + s.m12,
        s.m01 * (x + w)  + s.m11 * y        + s.m12,
        s.m01 * x        + s.m11 * (y + h)  + s.m12,
        s.m01 * (x + w)  + s.m11 * (y + h)  + s.m12,
    };
    int dminX = (int)floorf(std::min(std::min(cx[0], cx[1]), std::min(cx[2], cx[3])));
    int dmaxX = (int)ceilf(std::max(std::max(cx[0], cx[1]), std::max(cx[2], cx[3])));
    int dminY = (int)floorf(std::min(std::min(cy[0], cy[1]), std::min(cy[2], cy[3])));
    int dmaxY = (int)ceilf(std::max(std::max(cy[0], cy[1]), std::max(cy[2], cy[3])));
    dminX = std::max(0, dminX); dmaxX = std::min(c->width, dmaxX);
    dminY = std::max(0, dminY); dmaxY = std::min(c->height, dmaxY);

    // inverse matrix for source-coordinate recovery
    float det = s.m00 * s.m11 - s.m10 * s.m01;
    if (fabsf(det) < 1e-9f) { cpuModified(c); return; }
    float i00 = s.m11 / det, i10 = -s.m10 / det;
    float i01 = -s.m01 / det, i11 = s.m00 / det;

    for (int dy = dminY; dy < dmaxY; dy++) {
        for (int dx = dminX; dx < dmaxX; dx++) {
            float ux = dx - s.m02, uy = dy - s.m12;
            float sx = i00 * ux + i10 * uy;
            float sy = i01 * ux + i11 * uy;
            if (sx < x || sy < y || sx >= x + w || sy >= y + h) continue;
            if (!insideClip(c, dx, dy)) continue;
            // gradient evaluated in user space (source coords)
            RGBA col = fillColorAt(c, (int)sx, (int)sy);
            col.a = uint8_t(col.a * s.globalAlpha);
            blendPixel(px(c, dx, dy), col, cpuGco(c));
        }
    }
    cpuModified(c);
}

void clearRect(dom::Canvas *c, int x, int y, int w, int h) {
    settleRepaint();
    ScopeUs timer(g_stats.clearRectUs);
    g_stats.clearRectCalls++;
    if (w == 0 || h == 0) return;
    if (isLazyBlank(c)) return;

    const CanvasStyle &s = c->state;
    c->version++;
    if (g_backend && g_backend->clearRect(c, x, y, w, h)) {
        g_stats.gpuClearRect++;
        c->dirty = true;
        return;
    }

    const float ux0 = std::min((float)x, (float)(x + w));
    const float uy0 = std::min((float)y, (float)(y + h));
    const float ux1 = std::max((float)x, (float)(x + w));
    const float uy1 = std::max((float)y, (float)(y + h));

    // A full-canvas unclipped, untransformed clear overwrites every pixel;
    // reading pixels back from GPU just to zero them wastes ~11 ms per flash.
    if (!s.hasTransform && !s.clipping &&
        ux0 <= 0.0f && uy0 <= 0.0f &&
        ux1 >= (float)c->width && uy1 >= (float)c->height) {
        if (c->width > 0 && c->height > 0) {
            // Queued draws may still read these pixels: a plugin that draws
            // each text into one scratch bitmap, copies it to a window and
            // clears it (MechPen_SharpText) lost the text.
            syncBeforeCpuMutation(c);
            if (!tryAllocPixels(c, (size_t)c->width * (size_t)c->height, true)) {
                storeBlank(c, true);
                c->coverage.reset();
                c->dirty = true;
                return;
            }
        }
        cpuModified(c);
        return;
    }

    if (!syncToCpu(c)) return;

    if (!s.hasTransform) {
        int x0 = std::max(0, (int)std::floor(ux0));
        int y0 = std::max(0, (int)std::floor(uy0));
        int x1 = std::min(c->width, (int)std::ceil(ux1));
        int y1 = std::min(c->height, (int)std::ceil(uy1));

        if (!s.clipping) {
            if (x1 > x0 && y1 > y0) {
                for (int j = y0; j < y1; ++j)
                    memset(&px(c, x0, j), 0,
                           (size_t)(x1 - x0) * sizeof(RGBA));
            }
        } else {
            for (int j = y0; j < y1; ++j)
                for (int i = x0; i < x1; ++i)
                    if (insideClip(c, i, j))
                        px(c, i, j) = {0, 0, 0, 0};
        }
        cpuModified(c);
        return;
    }

    // clearRect is transformed by the current CTM, while the active clipping
    // region is already fixed in canvas/device coordinates. Rasterize the
    // transformed rectangle by walking its device-space AABB and mapping each
    // pixel back into user space.
    float cx[4] = {
        s.m00 * ux0 + s.m10 * uy0 + s.m02,
        s.m00 * ux1 + s.m10 * uy0 + s.m02,
        s.m00 * ux0 + s.m10 * uy1 + s.m02,
        s.m00 * ux1 + s.m10 * uy1 + s.m02,
    };
    float cy[4] = {
        s.m01 * ux0 + s.m11 * uy0 + s.m12,
        s.m01 * ux1 + s.m11 * uy0 + s.m12,
        s.m01 * ux0 + s.m11 * uy1 + s.m12,
        s.m01 * ux1 + s.m11 * uy1 + s.m12,
    };

    int dminX = std::max(0, (int)std::floor(
        std::min(std::min(cx[0], cx[1]), std::min(cx[2], cx[3]))));
    int dmaxX = std::min(c->width, (int)std::ceil(
        std::max(std::max(cx[0], cx[1]), std::max(cx[2], cx[3]))));
    int dminY = std::max(0, (int)std::floor(
        std::min(std::min(cy[0], cy[1]), std::min(cy[2], cy[3]))));
    int dmaxY = std::min(c->height, (int)std::ceil(
        std::max(std::max(cy[0], cy[1]), std::max(cy[2], cy[3]))));

    const float det = s.m00 * s.m11 - s.m10 * s.m01;
    if (std::fabs(det) < 1e-9f) {
        cpuModified(c);
        return;
    }
    const float i00 = s.m11 / det;
    const float i10 = -s.m10 / det;
    const float i01 = -s.m01 / det;
    const float i11 = s.m00 / det;

    for (int dy = dminY; dy < dmaxY; ++dy) {
        for (int dx = dminX; dx < dmaxX; ++dx) {
            if (!insideClip(c, dx, dy)) continue;
            const float tx = dx - s.m02;
            const float ty = dy - s.m12;
            const float sx = i00 * tx + i10 * ty;
            const float sy = i01 * tx + i11 * ty;
            if (sx >= ux0 && sx < ux1 && sy >= uy0 && sy < uy1)
                px(c, dx, dy) = {0, 0, 0, 0};
        }
    }
    cpuModified(c);
}

static bool g_fastTone = true;
void setFastTone(bool on) { g_fastTone = on; }

// n premultiplied pixels drawn over n others.
static void overRow(RGBA *drow, const RGBA *srow, int count) {
    auto mul255 = [](uint32_t a, uint32_t b) -> uint32_t {
        const uint32_t t = a * b + 128u;
        return (t + (t >> 8)) >> 8;
    };
    int i = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    auto mul255_u8x8 = [](uint8x8_t a, uint8x8_t b) -> uint8x8_t {
        const uint16x8_t t = vaddq_u16(vmull_u8(a, b), vdupq_n_u16(128));
        return vshrn_n_u16(vaddq_u16(t, vshrq_n_u16(t, 8)), 8);
    };
    const uint8x8_t v255 = vdup_n_u8(255);
    for (; i + 8 <= count; i += 8) {
        const uint8x8x4_t sp = vld4_u8(reinterpret_cast<const uint8_t *>(srow + i));
        const uint8x8x4_t dp = vld4_u8(reinterpret_cast<const uint8_t *>(drow + i));
        const uint8x8_t invSa = vsub_u8(v255, sp.val[3]);
        uint8x8x4_t out;
        for (int k = 0; k < 4; ++k) out.val[k] = vqadd_u8(sp.val[k], mul255_u8x8(dp.val[k], invSa));
        vst4_u8(reinterpret_cast<uint8_t *>(drow + i), out);
    }
#endif
    for (; i < count; ++i) {
        const RGBA sp = srow[i];
        if (sp.a == 0u) continue;
        if (sp.a == 255u) { drow[i] = sp; continue; }
        RGBA &d = drow[i];
        if (d.a == 0u) { d = sp; continue; }
        const uint32_t invSa = 255u - sp.a;
        d.r = (uint8_t)std::min(255u, sp.r + mul255(d.r, invSa));
        d.g = (uint8_t)std::min(255u, sp.g + mul255(d.g, invSa));
        d.b = (uint8_t)std::min(255u, sp.b + mul255(d.b, invSa));
        d.a = (uint8_t)std::min(255u, sp.a + mul255(d.a, invSa));
    }
}

// Bilinear scaling of premultiplied pixels, clamped at the source's edges.
static void scaleSmooth(const RGBA *in, int stride, int sw, int sh, RGBA *out, int dw, int dh) {
    auto place = [](int i, int from, int to, int &lo, int &hi, uint32_t &f) {
        const float at = std::max(0.f, (i + 0.5f) * from / to - 0.5f);
        lo = std::min((int)at, from - 1);
        hi = std::min(lo + 1, from - 1);
        f = (uint32_t)((at - (int)at) * 256.f);
    };
    for (int y = 0; y < dh; ++y) {
        int y0, y1; uint32_t fy;
        place(y, sh, dh, y0, y1, fy);
        const RGBA *a = in + (size_t)y0 * stride, *b = in + (size_t)y1 * stride;
        for (int x = 0; x < dw; ++x, ++out) {
            int x0, x1; uint32_t fx;
            place(x, sw, dw, x0, x1, fx);
            auto mix = [&](uint32_t p, uint32_t q, uint32_t r, uint32_t s) {
                const uint32_t top = p * (256u - fx) + q * fx, bottom = r * (256u - fx) + s * fx;
                return (uint8_t)((top * (256u - fy) + bottom * fy + 32768u) >> 16);
            };
            out->r = mix(a[x0].r, a[x1].r, b[x0].r, b[x1].r);
            out->g = mix(a[x0].g, a[x1].g, b[x0].g, b[x1].g);
            out->b = mix(a[x0].b, a[x1].b, b[x0].b, b[x1].b);
            out->a = mix(a[x0].a, a[x1].a, b[x0].a, b[x1].a);
        }
    }
}

static bool g_fastPixels = true;
void setFastPixels(bool on) { g_fastPixels = on; }
static bool g_plainPaths = true;
void setPlainPaths(bool on) { g_plainPaths = on; }
static bool g_repeatPixels = true;
void setRepeatPixels(bool on) { g_repeatPixels = on; }
void setWebglMultiply(bool on) { g_webglMultiply = on; }

// Lighting plugins draw a light and its shadow into textures of a few hundred
// pixels a side for every step. On the CPU that was 160,000 pixels four times
// over and an upload, each frame (#130). Such a texture goes to the GPU after 8
// frames in a row, and back for good when the CPU keeps needing its pixels.
static bool g_redrawnTextures = true;
void setRedrawnTextures(bool on) { g_redrawnTextures = on; }
static constexpr int kRedrawnFrames = 8, kRedrawnReadBacks = 3;
static std::vector<dom::Canvas *> g_redrawn;   // at most kRedrawnMost: each is a render target
static constexpr size_t kRedrawnMost = 8;
static void forgetRedrawn(dom::Canvas *c) {
    if (!c->redrawn) return;
    c->redrawn = false;
    g_redrawn.erase(std::remove(g_redrawn.begin(), g_redrawn.end(), c), g_redrawn.end());
}
static void noteReadBack(dom::Canvas *c) {
    if (!c->redrawn) return;
    if (c->drawnIntoFrame - c->readBackFrame > 300) c->readBacks = 0;   // a snapshot now and then is no reason
    c->readBackFrame = c->drawnIntoFrame;
    if (++c->readBacks >= kRedrawnReadBacks) forgetRedrawn(c);
}
void drawnInto(dom::Canvas *c, int frame) {
    c->webglMultiply = g_webglMultiply;
    if (!g_redrawnTextures || c->preferCpu || frame == c->drawnIntoFrame) return;
    // A scene may draw every second or third frame only.
    c->redrawnFrames = !c->redrawn && frame - c->drawnIntoFrame <= 4 ? c->redrawnFrames + 1 : 1;
    c->drawnIntoFrame = frame;
    if (c->redrawn || c->readBacks >= kRedrawnReadBacks) return;
    if (c->redrawnFrames < kRedrawnFrames) return;
    c->redrawnFrames = 0;
    if ((int64_t)c->width * c->height >= dom::kGpuPixels || !dom::redrawnSize(c) ||
        g_redrawn.size() >= kRedrawnMost) return;
    settleRepaint();
    c->redrawn = true;
    g_redrawn.push_back(c);
}

// Blends where a source pixel without alpha changes nothing.
static inline bool clearKeeps(dom::Gco g) {
    return g == dom::Gco::LIGHTER || g == dom::Gco::MULTIPLY || g == dom::Gco::SCREEN ||
           g == dom::Gco::DIFFERENCE || g == dom::Gco::DARKEN || g == dom::Gco::SUBTRACT ||
           g == dom::Gco::MULTIPLY_WEBGL;
}

// blendPixel for the common pixels of light and shadow maps, in whole numbers.
static inline void blendMapPixel(RGBA &d, RGBA col, dom::Gco g) {
    if (col.a == 255) {
        if (g == dom::Gco::LIGHTER) {
            d.r = (uint8_t)std::min(255u, (unsigned)d.r + col.r);
            d.g = (uint8_t)std::min(255u, (unsigned)d.g + col.g);
            d.b = (uint8_t)std::min(255u, (unsigned)d.b + col.b);
            d.a = 255;
            return;
        }
        if ((g == dom::Gco::MULTIPLY && d.a == 255) || g == dom::Gco::MULTIPLY_WEBGL) {
            auto times = [](unsigned a, unsigned b) { const unsigned p = a * b; return (uint8_t)((p + 1 + (p >> 8)) >> 8); };
            d.r = times(d.r, col.r); d.g = times(d.g, col.g); d.b = times(d.b, col.b);
            d.a = 255;
            return;
        }
    }
    blendPixel(d, col, g);
}

// The start of a multiply row whose pixels are all opaque on both sides, as
// blendMapPixel does them; returns how many it did. webgl: only the source has
// to be opaque.
static int multiplyOpaque(RGBA *d, const RGBA *s, int n, bool webgl) {
    int i = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    const uint16x8_t one = vdupq_n_u16(1);
    for (; i + 8 <= n; i += 8) {
        uint8x8x4_t a = vld4_u8(reinterpret_cast<const uint8_t *>(d + i));
        const uint8x8x4_t b = vld4_u8(reinterpret_cast<const uint8_t *>(s + i));
        if (webgl) a.val[3] = vdup_n_u8(255);
        if (vget_lane_u64(vreinterpret_u64_u8(vand_u8(a.val[3], b.val[3])), 0) != ~0ull) break;
        for (int k = 0; k < 3; ++k) {
            const uint16x8_t p = vmull_u8(a.val[k], b.val[k]);
            a.val[k] = vshrn_n_u16(vaddq_u16(vsraq_n_u16(p, p, 8), one), 8);
        }
        vst4_u8(reinterpret_cast<uint8_t *>(d + i), a);
    }
#else
    auto times = [](unsigned a, unsigned b) { const unsigned p = a * b; return (uint8_t)((p + 1 + (p >> 8)) >> 8); };
    for (; i < n && ((webgl ? 255 : d[i].a) & s[i].a) == 255; ++i) {
        d[i].a = 255;
        d[i].r = times(d[i].r, s[i].r); d[i].g = times(d[i].g, s[i].g); d[i].b = times(d[i].b, s[i].b);
    }
#endif
    return i;
}

static bool g_clipSources = true;
void setClipSources(bool on) { g_clipSources = on; }

static bool insideSource(const DrawItem &it) {
    return it.sx >= 0 && it.sy >= 0 && (int64_t)it.sx + it.sw <= it.src->width && (int64_t)it.sy + it.sh <= it.src->height;
}

// Cuts an item to the part its source has, as a browser does. False: it has
// none and nothing is drawn. Tiles of a sheet a game leaves empty are such
// draws, a thousand a frame; none of them could go through the draw queue
// (#124, #125). A cut that would leave part of a canvas pixel is not made.
static bool clipSource(DrawItem &it) {
    if (it.sw <= 0 || it.sh <= 0 || it.dw <= 0 || it.dh <= 0 || insideSource(it)) return true;
    const int64_t right = (int64_t)it.sx + it.sw, bottom = (int64_t)it.sy + it.sh;
    if (it.sx >= it.src->width || it.sy >= it.src->height || right <= 0 || bottom <= 0) return false;
    const int64_t l = std::max(0, -it.sx), t = std::max(0, -it.sy);
    const int64_t r = std::max<int64_t>(0, right - it.src->width), b = std::max<int64_t>(0, bottom - it.src->height);
    if (l * it.dw % it.sw || r * it.dw % it.sw || t * it.dh % it.sh || b * it.dh % it.sh) return true;
    const int dl = (int)(l * it.dw / it.sw), dr = (int)(r * it.dw / it.sw);
    const int dt = (int)(t * it.dh / it.sh), db = (int)(b * it.dh / it.sh);
    it.sx += (int)l; it.sy += (int)t; it.sw -= (int)(l + r); it.sh -= (int)(t + b);
    it.dx += dl; it.dy += dt; it.dw -= dl + dr; it.dh -= dt + db;
    return true;
}

void drawImage(dom::Canvas *dst, const dom::Canvas *src,
               int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh) {
    settleRepaint();
    ScopeUs timer(g_stats.drawImageUs);
    g_stats.drawImageCalls++;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    if (isLazyBlank(src) && transparentSrcIsNoop(dst->state.gco) &&
        !effects::active(dst->state)) return;
    if (effects::active(dst->state) &&
        effects::drawImage(dst, src, sx, sy, sw, sh, dx, dy, dw, dh)) return;
    const CanvasStyle &s = dst->state;
    if (g_clipSources && src) {
        DrawItem it;
        it.src = src;
        it.sx = sx; it.sy = sy; it.sw = sw; it.sh = sh;
        it.dx = dx; it.dy = dy; it.dw = dw; it.dh = dh;
        if (!clipSource(it)) return;
        sx = it.sx; sy = it.sy; sw = it.sw; sh = it.sh;
        dx = it.dx; dy = it.dy; dw = it.dw; dh = it.dh;
    }

    dst->version++;
    if (g_backend && g_backend->drawImage(dst, src, sx, sy, sw, sh,
                                          dx, dy, dw, dh)) {
        g_stats.gpuDrawImage++;
        storeBlank(dst, false);
        dst->dirty = true;
        return;
    }
    if (!syncToCpu(dst)) return;
    // A big source without CPU pixels (a tiled image) is read row band by
    // row band instead of being brought back whole: that needs one block of
    // its full size, which a fragmented heap may not have.
    const RGBA *srcRows = nullptr;
    int rowLo = 0, rowHi = src->height;
    {
        const size_t srcCount = (size_t)src->width * src->height;
        const int lo = std::max(0, sy), hi = std::min(src->height, sy + sh);
        if (g_backend && src != dst && hi > lo && src->pixels.size() < srcCount &&
            srcCount * sizeof(RGBA) >= (64u << 10)) {
            srcRows = g_backend->sourceRows(src, lo, hi - lo);
            if (srcRows) { rowLo = lo; rowHi = hi; }
        }
    }
    if (!srcRows) {
        if (!syncToCpu(const_cast<dom::Canvas *>(src))) return;
        srcRows = src->pixels.data();
    }

    // Browsers smooth an enlarged image. Nearest-pixel steps showed as hard
    // edges in small light maps that a plugin scales up (issue 118). Large ones
    // are left to the GPU unless the context asks for them.
    // The image is brought to its size on the canvas first; the transform then
    // places it pixel for pixel.
    // Only the part that shows: a map zoomed five times is 16 million pixels
    // for one screen of them. Two source pixels stay around it for the blend.
    if (s.hasTransform && s.m01 == 0.f && s.m10 == 0.f && s.m00 > 1.f && s.m11 > 1.f &&
        dw == sw && dh == sh && src != dst &&
        (double)dw * s.m00 * dh * s.m11 > 2.0 * dst->width * dst->height) {
        auto cut = [](float scale, float move, int size, int &from, int &to, int &len) {
            const int lo = std::max(0, (int)std::floor(-move / scale) - to - 2);
            const int hi = std::min(len, (int)std::ceil((size - move) / scale) - to + 2);
            if (hi <= lo) return false;
            from += lo; to += lo; len = hi - lo;
            return true;
        };
        if (!cut(s.m00, s.m02, dst->width, sx, dx, sw) ||
            !cut(s.m11, s.m12, dst->height, sy, dy, sh)) {
            cpuModified(dst);
            return;
        }
        dw = sw; dh = sh;
    }
    int fw = dw, fh = dh;
    if (s.hasTransform) {
        fw = (int)std::lround(std::min(4096.f, dw * std::hypot(s.m00, s.m01)));
        fh = (int)std::lround(std::min(4096.f, dh * std::hypot(s.m10, s.m11)));
    }
#ifdef __vita__
    constexpr int64_t kSmoothMost = 65536;
#else
    constexpr int64_t kSmoothMost = 4 << 20;
#endif
    if (smoothScaling(s, src, sx, sy, sw, sh, dw, dh) && fw > 0 && fh > 0 &&
        (s.imageSmoothingQuality == "high" || (int64_t)fw * fh <= kSmoothMost) &&
        sx >= 0 && sx + sw <= src->width && sy >= rowLo && sy + sh <= rowHi) {
        static dom::Canvas scaled;
        std::vector<RGBA> out((size_t)fw * fh);
        scaleSmooth(srcRows + (size_t)(sy - rowLo) * src->width + sx, src->width, sw, sh,
                    out.data(), fw, fh);
        scaled.pixels.swap(out);
        scaled.width = fw; scaled.height = fh;
        src = &scaled;
        srcRows = scaled.pixels.data();
        sx = sy = rowLo = 0;
        sw = fw; sh = rowHi = fh;
    }

    // Fast path for unscaled 1:1 COPY (e.g. MV Sprite._executeTint): direct row memcpy.
    if (!s.hasTransform && !s.clipping && s.globalAlpha >= 1.f && src != dst &&
        s.gco == dom::Gco::COPY && sw == dw && sh == dh &&
        sx >= 0 && sy >= 0 && sx + sw <= src->width && sy + sh <= src->height) {
        int minX = std::max(0, dx), maxX = std::min(dst->width, dx + dw);
        int minY = std::max(0, dy), maxY = std::min(dst->height, dy + dh);
        const int copyW = maxX - minX;
        if (copyW > 0 && minY < maxY) {
            const int srcX0 = sx + (minX - dx);
            for (int yy = minY; yy < maxY; ++yy) {
                const int srcY = sy + (yy - dy);
                if (srcY < rowLo || srcY >= rowHi) continue;
                const RGBA *srow = srcRows + (size_t)(srcY - rowLo) * src->width + srcX0;
                RGBA *drow = &px(dst, minX, yy);
                std::memcpy(drow, srow, (size_t)copyW * sizeof(RGBA));
            }
        }
        cpuModified(dst);
        return;
    }

    // Fast path for unscaled 1:1 DESTINATION_IN (MV Sprite._executeTint alpha mask):
    // multiplies destination premultiplied RGBA by source alpha without float/affine cost.
    if (!s.hasTransform && !s.clipping && s.globalAlpha >= 1.f && src != dst &&
        s.gco == dom::Gco::DESTINATION_IN && sw == dw && sh == dh &&
        sx >= 0 && sy >= 0 && sx + sw <= src->width && sy + sh <= src->height) {
        int minX = std::max(0, dx), maxX = std::min(dst->width, dx + dw);
        int minY = std::max(0, dy), maxY = std::min(dst->height, dy + dh);
        if (minX < maxX && minY < maxY) {
            const int srcX0 = sx + (minX - dx);
            for (int yy = minY; yy < maxY; ++yy) {
                const int srcY = sy + (yy - dy);
                if (srcY < rowLo || srcY >= rowHi) continue;
                const RGBA *srow = srcRows + (size_t)(srcY - rowLo) * src->width + srcX0;
                RGBA *drow = &px(dst, minX, yy);
                const int count = maxX - minX;
                for (int i = 0; i < count; ++i) {
                    const uint32_t sa = srow[i].a;
                    if (sa == 255u) continue;
                    if (sa == 0u) {
                        drow[i] = {0, 0, 0, 0};
                        continue;
                    }
                    RGBA &d = drow[i];
                    const uint32_t vr = (uint32_t)d.r * sa + 128u;
                    const uint32_t vg = (uint32_t)d.g * sa + 128u;
                    const uint32_t vb = (uint32_t)d.b * sa + 128u;
                    const uint32_t va = (uint32_t)d.a * sa + 128u;
                    d.r = (uint8_t)((vr + (vr >> 8)) >> 8);
                    d.g = (uint8_t)((vg + (vg >> 8)) >> 8);
                    d.b = (uint8_t)((vb + (vb >> 8)) >> 8);
                    d.a = (uint8_t)((va + (va >> 8)) >> 8);
                }
            }
        }
        cpuModified(dst);
        return;
    }

    // Fast premultiplied-to-premultiplied integer SOURCE_OVER path (identity or
    // axis-aligned translate/positive-scale, any globalAlpha 0..1, different canvases).
    // Both src and dst hold premultiplied RGBA, so avoiding straightPixel() removes
    // 3 software integer divisions + float blends per pixel on ARMv7 Cortex-A9.
    const bool axisAlignedImg = !s.hasTransform ||
                                (s.m01 == 0.f && s.m10 == 0.f && s.m00 > 0.f && s.m11 > 0.f);
    if (axisAlignedImg && src != dst && s.gco == dom::Gco::SOURCE_OVER &&
        sx >= 0 && sy >= 0 && sx + sw <= src->width && sy + sh <= src->height) {
        const uint32_t ua = (uint32_t)std::min(255, std::max(0, (int)std::lround(s.globalAlpha * 255.f)));
        if (ua == 0u) { cpuModified(dst); return; }
        const float x0 = s.hasTransform ? (s.m00 * dx + s.m02) : (float)dx;
        const float y0 = s.hasTransform ? (s.m11 * dy + s.m12) : (float)dy;
        const float dwF = s.hasTransform ? (dw * s.m00) : (float)dw;
        const float dhF = s.hasTransform ? (dh * s.m11) : (float)dh;
        int minX = std::max(0, (int)std::floor(x0));
        int maxX = std::min(dst->width, (int)std::ceil(x0 + dwF));
        int minY = std::max(0, (int)std::floor(y0));
        int maxY = std::min(dst->height, (int)std::ceil(y0 + dhF));
        if (s.clipping) {
            minX = std::max(minX, (int)std::ceil(s.clipX));
            maxX = std::min(maxX, (int)std::ceil(s.clipX + s.clipW));
            minY = std::max(minY, (int)std::ceil(s.clipY));
            maxY = std::min(maxY, (int)std::ceil(s.clipY + s.clipH));
        }
        if (minX >= maxX || minY >= maxY) { cpuModified(dst); return; }
        auto mul255 = [](uint32_t a, uint32_t b) -> uint32_t {
            const uint32_t t = a * b + 128u;
            return (t + (t >> 8)) >> 8;
        };
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        auto mul255_u8x8 = [](uint8x8_t a, uint8x8_t b) -> uint8x8_t {
            const uint16x8_t t = vaddq_u16(vmull_u8(a, b), vdupq_n_u16(128));
            return vshrn_n_u16(vaddq_u16(t, vshrq_n_u16(t, 8)), 8);
        };
        auto blendPremulRowAlphaNeon = [&](RGBA *drow, const RGBA *srow, int count, uint8_t alpha8) {
            int i = 0;
            const uint8x8_t v255 = vdup_n_u8(255);
            const uint8x8_t vUa = vdup_n_u8(alpha8);
            for (; i + 8 <= count; i += 8) {
                const uint8x8x4_t sp = vld4_u8(reinterpret_cast<const uint8_t *>(srow + i));
                const uint8x8x4_t dp = vld4_u8(reinterpret_cast<const uint8_t *>(drow + i));
                const uint8x8_t pr = mul255_u8x8(sp.val[0], vUa);
                const uint8x8_t pg = mul255_u8x8(sp.val[1], vUa);
                const uint8x8_t pb = mul255_u8x8(sp.val[2], vUa);
                const uint8x8_t pa = mul255_u8x8(sp.val[3], vUa);
                const uint8x8_t invSa = vsub_u8(v255, pa);
                uint8x8x4_t out;
                out.val[0] = vqadd_u8(pr, mul255_u8x8(dp.val[0], invSa));
                out.val[1] = vqadd_u8(pg, mul255_u8x8(dp.val[1], invSa));
                out.val[2] = vqadd_u8(pb, mul255_u8x8(dp.val[2], invSa));
                out.val[3] = vqadd_u8(pa, mul255_u8x8(dp.val[3], invSa));
                vst4_u8(reinterpret_cast<uint8_t *>(drow + i), out);
            }
            for (; i < count; ++i) {
                const RGBA sp = srow[i];
                if (sp.a == 0u) continue;
                const uint32_t pa = mul255(sp.a, alpha8);
                if (pa == 0u) continue;
                const uint32_t pr = mul255(sp.r, alpha8);
                const uint32_t pg = mul255(sp.g, alpha8);
                const uint32_t pb = mul255(sp.b, alpha8);
                RGBA &d = drow[i];
                if (d.a == 0u) {
                    d = {(uint8_t)pr, (uint8_t)pg, (uint8_t)pb, (uint8_t)pa};
                    continue;
                }
                const uint32_t invSa = 255u - pa;
                const uint32_t r = pr + mul255(d.r, invSa);
                const uint32_t g = pg + mul255(d.g, invSa);
                const uint32_t b = pb + mul255(d.b, invSa);
                const uint32_t a = pa + mul255(d.a, invSa);
                d.r = (uint8_t)(r > 255u ? 255u : r);
                d.g = (uint8_t)(g > 255u ? 255u : g);
                d.b = (uint8_t)(b > 255u ? 255u : b);
                d.a = (uint8_t)(a > 255u ? 255u : a);
            }
        };
#endif
        const bool isUnitScale = !s.hasTransform || (s.m00 == 1.f && s.m11 == 1.f);
        const int txInt = (int)std::floor(x0);
        const int tyInt = (int)std::floor(y0);
        if (isUnitScale && sw == dw && sh == dh &&
            (float)txInt == x0 && (float)tyInt == y0) {
            const int srcX0 = sx + (minX - txInt);
            const int count = maxX - minX;
            if (ua == 255u) {
                for (int yy = minY; yy < maxY; ++yy) {
                    const int srcY = sy + (yy - tyInt);
                    if (srcY < rowLo || srcY >= rowHi) continue;
                    const RGBA *srow = srcRows + (size_t)(srcY - rowLo) * src->width + srcX0;
                    RGBA *drow = &px(dst, minX, yy);
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
                    overRow(drow, srow, count);
#else
                    for (int i = 0; i < count; ++i) {
                        const RGBA sp = srow[i];
                        if (sp.a == 0u) continue;
                        if (sp.a == 255u) { drow[i] = sp; continue; }
                        RGBA &d = drow[i];
                        if (d.a == 0u) { d = sp; continue; }
                        const uint32_t invSa = 255u - sp.a;
                        const uint32_t r = sp.r + mul255(d.r, invSa);
                        const uint32_t g = sp.g + mul255(d.g, invSa);
                        const uint32_t b = sp.b + mul255(d.b, invSa);
                        const uint32_t a = sp.a + mul255(d.a, invSa);
                        d.r = (uint8_t)(r > 255u ? 255u : r);
                        d.g = (uint8_t)(g > 255u ? 255u : g);
                        d.b = (uint8_t)(b > 255u ? 255u : b);
                        d.a = (uint8_t)(a > 255u ? 255u : a);
                    }
#endif
                }
            } else {
                for (int yy = minY; yy < maxY; ++yy) {
                    const int srcY = sy + (yy - tyInt);
                    if (srcY < rowLo || srcY >= rowHi) continue;
                    const RGBA *srow = srcRows + (size_t)(srcY - rowLo) * src->width + srcX0;
                    RGBA *drow = &px(dst, minX, yy);
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
                    blendPremulRowAlphaNeon(drow, srow, count, (uint8_t)ua);
#else
                    for (int i = 0; i < count; ++i) {
                        const RGBA sp = srow[i];
                        if (sp.a == 0u) continue;
                        const uint32_t pa = mul255(sp.a, ua);
                        if (pa == 0u) continue;
                        const uint32_t pr = mul255(sp.r, ua);
                        const uint32_t pg = mul255(sp.g, ua);
                        const uint32_t pb = mul255(sp.b, ua);
                        RGBA &d = drow[i];
                        if (d.a == 0u) {
                            d = {(uint8_t)pr, (uint8_t)pg, (uint8_t)pb, (uint8_t)pa};
                            continue;
                        }
                        const uint32_t invSa = 255u - pa;
                        const uint32_t r = pr + mul255(d.r, invSa);
                        const uint32_t g = pg + mul255(d.g, invSa);
                        const uint32_t b = pb + mul255(d.b, invSa);
                        const uint32_t a = pa + mul255(d.a, invSa);
                        d.r = (uint8_t)(r > 255u ? 255u : r);
                        d.g = (uint8_t)(g > 255u ? 255u : g);
                        d.b = (uint8_t)(b > 255u ? 255u : b);
                        d.a = (uint8_t)(a > 255u ? 255u : a);
                    }
#endif
                }
            }
            cpuModified(dst);
            return;
        }
        static std::vector<int> cols;
        const int spanW = maxX - minX;
        cols.resize((size_t)spanW);
        const float invDw = (float)sw / dwF;
        const float invDh = (float)sh / dhF;
        int validLo = spanW, validHi = 0;
        for (int xx = minX; xx < maxX; ++xx) {
            const float pxLocal = (xx + 0.5f) - x0;
            int srcX = -1;
            if (pxLocal >= 0.f && pxLocal < dwF) {
                srcX = sx + (int)(pxLocal * invDw);
                if (srcX < 0 || srcX >= src->width) srcX = -1;
            }
            const int ci = xx - minX;
            cols[(size_t)ci] = srcX;
            if (srcX >= 0) {
                if (ci < validLo) validLo = ci;
                if (ci + 1 > validHi) validHi = ci + 1;
            }
        }
        if (validLo >= validHi) { cpuModified(dst); return; }
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        static std::vector<RGBA> scaledRow;
        const int activeW = validHi - validLo;
        scaledRow.resize((size_t)activeW);
        const int *colPtr = cols.data() + validLo;
        int lastSrcY = -1;
#endif
        for (int yy = minY; yy < maxY; ++yy) {
            const float pyLocal = (yy + 0.5f) - y0;
            if (pyLocal < 0.f || pyLocal >= dhF) continue;
            const int srcY = sy + (int)(pyLocal * invDh);
            if (srcY < rowLo || srcY >= rowHi) continue;
            const RGBA *srow = srcRows + (size_t)(srcY - rowLo) * src->width;
            RGBA *drow = &px(dst, 0, yy);
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
            // When vertically upscaling (e.g. Window._refreshBack 95x95 -> 544x675),
            // consecutive dst rows share the same srcY; reuse the gathered row!
            if (srcY != lastSrcY) {
                RGBA *gout = scaledRow.data();
                for (int i = 0; i < activeW; ++i) {
                    const int sxIdx = colPtr[i];
                    gout[i] = sxIdx >= 0 ? srow[sxIdx] : RGBA{0, 0, 0, 0};
                }
                lastSrcY = srcY;
            }
            if (ua == 255u) {
                overRow(drow + minX + validLo, scaledRow.data(), activeW);
            } else {
                blendPremulRowAlphaNeon(drow + minX + validLo, scaledRow.data(), activeW, (uint8_t)ua);
            }
#else
            if (ua == 255u) {
                for (int xx = minX; xx < maxX; ++xx) {
                    const int srcX = cols[(size_t)(xx - minX)];
                    if (srcX < 0) continue;
                    const RGBA sp = srow[srcX];
                    if (sp.a == 0u) continue;
                    if (sp.a == 255u) { drow[xx] = sp; continue; }
                    RGBA &d = drow[xx];
                    if (d.a == 0u) { d = sp; continue; }
                    const uint32_t invSa = 255u - sp.a;
                    const uint32_t r = sp.r + mul255(d.r, invSa);
                    const uint32_t g = sp.g + mul255(d.g, invSa);
                    const uint32_t b = sp.b + mul255(d.b, invSa);
                    const uint32_t a = sp.a + mul255(d.a, invSa);
                    d.r = (uint8_t)(r > 255u ? 255u : r);
                    d.g = (uint8_t)(g > 255u ? 255u : g);
                    d.b = (uint8_t)(b > 255u ? 255u : b);
                    d.a = (uint8_t)(a > 255u ? 255u : a);
                }
            } else {
                for (int xx = minX; xx < maxX; ++xx) {
                    const int srcX = cols[(size_t)(xx - minX)];
                    if (srcX < 0) continue;
                    const RGBA sp = srow[srcX];
                    if (sp.a == 0u) continue;
                    const uint32_t pa = mul255(sp.a, ua);
                    if (pa == 0u) continue;
                    const uint32_t pr = mul255(sp.r, ua);
                    const uint32_t pg = mul255(sp.g, ua);
                    const uint32_t pb = mul255(sp.b, ua);
                    RGBA &d = drow[xx];
                    if (d.a == 0u) {
                        d = {(uint8_t)pr, (uint8_t)pg, (uint8_t)pb, (uint8_t)pa};
                        continue;
                    }
                    const uint32_t invSa = 255u - pa;
                    const uint32_t r = pr + mul255(d.r, invSa);
                    const uint32_t g = pg + mul255(d.g, invSa);
                    const uint32_t b = pb + mul255(d.b, invSa);
                    const uint32_t a = pa + mul255(d.a, invSa);
                    d.r = (uint8_t)(r > 255u ? 255u : r);
                    d.g = (uint8_t)(g > 255u ? 255u : g);
                    d.b = (uint8_t)(b > 255u ? 255u : b);
                    d.a = (uint8_t)(a > 255u ? 255u : a);
                }
            }
#endif
        }
        cpuModified(dst);
        return;
    }

    const float alpha = s.globalAlpha;
    // Canvas drawImage transforms the destination QUAD, not one pixel at a
    // time. Forward-mapping source pixels to integer device coordinates left
    // gaps at scale > 1 (the vertical bars seen in stretched MZ window
    // selection cursors). Rasterize in device space and inverse-transform
    // each covered pixel instead, as fillRect/clearRect already do.
    const float x0 = (float)dx, y0 = (float)dy;
    const float x1 = (float)dx + dw, y1 = (float)dy + dh;
    const float m00 = s.hasTransform ? s.m00 : 1.f;
    const float m01 = s.hasTransform ? s.m01 : 0.f;
    const float m10 = s.hasTransform ? s.m10 : 0.f;
    const float m11 = s.hasTransform ? s.m11 : 1.f;
    const float m02 = s.hasTransform ? s.m02 : 0.f;
    const float m12 = s.hasTransform ? s.m12 : 0.f;
    const float det = m00 * m11 - m10 * m01;
    if (std::fabs(det) < 1e-9f) {
        cpuModified(dst);
        return;
    }
    const float tx[4] = {m00*x0+m10*y0+m02, m00*x1+m10*y0+m02,
                         m00*x0+m10*y1+m02, m00*x1+m10*y1+m02};
    const float ty[4] = {m01*x0+m11*y0+m12, m01*x1+m11*y0+m12,
                         m01*x0+m11*y1+m12, m01*x1+m11*y1+m12};
    const int minX = std::max(0, (int)std::floor(*std::min_element(tx, tx+4)));
    const int maxX = std::min(dst->width, (int)std::ceil(*std::max_element(tx, tx+4)));
    const int minY = std::max(0, (int)std::floor(*std::min_element(ty, ty+4)));
    const int maxY = std::min(dst->height, (int)std::ceil(*std::max_element(ty, ty+4)));
    const float i00 = m11 / det, i01 = -m01 / det;
    const float i10 = -m10 / det, i11 = m00 / det;
    // CSS canvas self-drawImage reads a snapshot of the source. Preserve that
    // behavior if a Pixi filter copies within the same backing canvas.
    std::vector<RGBA> original;
    const RGBA *sourcePixels = srcRows;
    if (src == dst) {
        original = src->pixels;
        sourcePixels = original.data();
    }
    if (s.gco == dom::Gco::SOURCE_OVER) {
        const uint32_t ua = (uint32_t)std::min(255, std::max(0, (int)std::lround(alpha * 255.f)));
        if (ua == 0u) { cpuModified(dst); return; }
        auto mul255 = [](uint32_t a, uint32_t b) -> uint32_t {
            const uint32_t t = a * b + 128u;
            return (t + (t >> 8)) >> 8;
        };
        const float swOverDw = (float)sw / (float)dw;
        const float shOverDh = (float)sh / (float)dh;
        for (int yy = minY; yy < maxY; ++yy) {
            const float v = (yy + 0.5f) - m12;
            for (int xx = minX; xx < maxX; ++xx) {
                if (!insideClip(dst, xx, yy)) continue;
                const float u = (xx + 0.5f) - m02;
                const float pxLocal = i00 * u + i10 * v - x0;
                const float pyLocal = i01 * u + i11 * v - y0;
                if (pxLocal < 0 || pyLocal < 0 || pxLocal >= dw || pyLocal >= dh)
                    continue;
                const int srcX = sx + (int)(pxLocal * swOverDw);
                const int srcY = sy + (int)(pyLocal * shOverDh);
                if (srcX < 0 || srcY < rowLo || srcX >= src->width || srcY >= rowHi)
                    continue;
                const RGBA sp = sourcePixels[(size_t)(srcY - rowLo) * src->width + srcX];
                if (sp.a == 0u) continue;
                if (ua == 255u) {
                    if (sp.a == 255u) { px(dst, xx, yy) = sp; continue; }
                    RGBA &d = px(dst, xx, yy);
                    if (d.a == 0u) { d = sp; continue; }
                    const uint32_t invSa = 255u - sp.a;
                    const uint32_t r = sp.r + mul255(d.r, invSa);
                    const uint32_t g = sp.g + mul255(d.g, invSa);
                    const uint32_t b = sp.b + mul255(d.b, invSa);
                    const uint32_t a = sp.a + mul255(d.a, invSa);
                    d.r = (uint8_t)(r > 255u ? 255u : r);
                    d.g = (uint8_t)(g > 255u ? 255u : g);
                    d.b = (uint8_t)(b > 255u ? 255u : b);
                    d.a = (uint8_t)(a > 255u ? 255u : a);
                } else {
                    const uint32_t pa = mul255(sp.a, ua);
                    if (pa == 0u) continue;
                    const uint32_t pr = mul255(sp.r, ua);
                    const uint32_t pg = mul255(sp.g, ua);
                    const uint32_t pb = mul255(sp.b, ua);
                    RGBA &d = px(dst, xx, yy);
                    if (d.a == 0u) {
                        d = {(uint8_t)pr, (uint8_t)pg, (uint8_t)pb, (uint8_t)pa};
                        continue;
                    }
                    const uint32_t invSa = 255u - pa;
                    const uint32_t r = pr + mul255(d.r, invSa);
                    const uint32_t g = pg + mul255(d.g, invSa);
                    const uint32_t b = pb + mul255(d.b, invSa);
                    const uint32_t a = pa + mul255(d.a, invSa);
                    d.r = (uint8_t)(r > 255u ? 255u : r);
                    d.g = (uint8_t)(g > 255u ? 255u : g);
                    d.b = (uint8_t)(b > 255u ? 255u : b);
                    d.a = (uint8_t)(a > 255u ? 255u : a);
                }
            }
        }
        cpuModified(dst);
        return;
    }
    if (g_fastPixels && m01 == 0.f && m10 == 0.f && minX < maxX) {
        // Upright: a row's source pixels are the same places on every row.
        static std::vector<int> cols;
        cols.assign((size_t)(maxX - minX), -1);
        for (int xx = minX; xx < maxX; ++xx) {
            const float pxLocal = i00 * ((xx + 0.5f) - m02) - x0;
            if (pxLocal < 0 || pxLocal >= dw) continue;
            const int srcX = sx + (int)(pxLocal * sw / dw);
            if (srcX >= 0 && srcX < src->width) cols[(size_t)(xx - minX)] = srcX;
        }
        const dom::Gco gco = cpuGco(dst);
        const bool skipClear = clearKeeps(gco);
        bool multiplyRow = g_repeatPixels && s.gco == dom::Gco::MULTIPLY && alpha == 1.f && !s.clipping && cols[0] >= 0;
        for (int k = 1; k < maxX - minX && multiplyRow; ++k) multiplyRow = cols[(size_t)k] == cols[0] + k;
        for (int yy = minY; yy < maxY; ++yy) {
            const float pyLocal = i11 * ((yy + 0.5f) - m12) - y0;
            if (pyLocal < 0 || pyLocal >= dh) continue;
            const int srcY = sy + (int)(pyLocal * sh / dh);
            if (srcY < rowLo || srcY >= rowHi) continue;
            const RGBA *row = sourcePixels + (size_t)(srcY - rowLo) * src->width;
            RGBA *out = &px(dst, 0, yy);
            int xx = minX;
            if (multiplyRow) xx += multiplyOpaque(out + minX, row + cols[0], maxX - minX, gco == dom::Gco::MULTIPLY_WEBGL);
            // The same two pixels blend to the same result: worked out once for
            // the pixels that need the slow blend in floats.
            uint32_t lastSrc = 0, lastDst = 0;
            RGBA lastOut{};
            bool have = false;
            for (; xx < maxX; ++xx) {
                const int srcX = cols[(size_t)(xx - minX)];
                if (srcX < 0 || (s.clipping && !insideClip(dst, xx, yy))) continue;
                const RGBA sp = row[srcX];
                if (sp.a == 0 && skipClear) continue;
                if (g_repeatPixels && (sp.a != 255 || (out[xx].a != 255 && s.gco != dom::Gco::LIGHTER))) {
                    uint32_t from, on;
                    std::memcpy(&from, &sp, 4);
                    std::memcpy(&on, &out[xx], 4);
                    if (have && from == lastSrc && on == lastDst) { out[xx] = lastOut; continue; }
                    RGBA col = straightPixel(sp);
                    col.a = uint8_t(col.a * alpha);
                    blendMapPixel(out[xx], col, gco);
                    lastSrc = from; lastDst = on; lastOut = out[xx]; have = true;
                    continue;
                }
                RGBA col = straightPixel(sp);
                col.a = uint8_t(col.a * alpha);
                blendMapPixel(out[xx], col, gco);
            }
        }
        cpuModified(dst);
        return;
    }
    for (int yy = minY; yy < maxY; ++yy) {
        for (int xx = minX; xx < maxX; ++xx) {
            if (!insideClip(dst, xx, yy)) continue;
            // Pixel centers avoid one-pixel holes at fractional translations.
            const float u = (xx + 0.5f) - m02;
            const float v = (yy + 0.5f) - m12;
            const float pxLocal = i00 * u + i10 * v - x0;
            const float pyLocal = i01 * u + i11 * v - y0;
            if (pxLocal < 0 || pyLocal < 0 || pxLocal >= dw || pyLocal >= dh)
                continue;
            const int srcX = sx + (int)(pxLocal * sw / dw);
            const int srcY = sy + (int)(pyLocal * sh / dh);
            if (srcX < 0 || srcY < rowLo || srcX >= src->width || srcY >= rowHi)
                continue;
            RGBA col = straightPixel(sourcePixels[(size_t)(srcY - rowLo) * src->width + srcX]);
            col.a = uint8_t(col.a * alpha);
            blendPixel(px(dst, xx, yy), col, cpuGco(dst));
        }
    }
    cpuModified(dst);
}

static bool g_batchRuns = true;
void setBatchRuns(bool on) { g_batchRuns = on; }
static bool g_trimDraws = true;
void setFewGlyphs(bool on) { g_fewGlyphs = on; }
void setTrimDraws(bool on) { g_trimDraws = on; }
void noteBatchGlDraw() { g_stats.batchGlDraws++; }

// The part of a picture an item shows, its colours multiplied by the tint.
static const dom::Canvas *tintedPart(const DrawItem &it) {
    static dom::Canvas part;
    const int w = it.src->width, h = it.src->height;
    if (it.sw <= 0 || it.sh <= 0 || it.sx < 0 || it.sy < 0 || it.sx + it.sw > w || it.sy + it.sh > h) return nullptr;
    if (!syncToCpu(const_cast<dom::Canvas *>(it.src))) return nullptr;
    if (it.src->pixels.size() < (size_t)w * h) return nullptr;
    const unsigned r = it.tint >> 16 & 255, g = it.tint >> 8 & 255, b = it.tint & 255;
    part.width = it.sw; part.height = it.sh;
    if (!tryAllocPixels(&part, (size_t)it.sw * (size_t)it.sh, false)) return nullptr;
    for (int y = 0; y < it.sh; ++y) {
        const RGBA *from = &it.src->pixels[(size_t)(it.sy + y) * w + it.sx];
        RGBA *to = &part.pixels[(size_t)y * it.sw];
        for (int x = 0; x < it.sw; ++x)
            to[x] = {uint8_t(from[x].r * r / 255), uint8_t(from[x].g * g / 255), uint8_t(from[x].b * b / 255), from[x].a};
    }
    part.version++;
    return &part;
}

// Has one drawImage smoothed exactly when its item asks for it.
struct ItemSmoothing {
    CanvasStyle &s;
    const bool enabled;
    std::string quality;
    ItemSmoothing(CanvasStyle &style, bool smooth) : s(style), enabled(style.imageSmoothingEnabled) {
        s.imageSmoothingEnabled = smooth;
        if (smooth) { quality = "high"; quality.swap(s.imageSmoothingQuality); }
    }
    ~ItemSmoothing() {
        if (s.imageSmoothingEnabled) quality.swap(s.imageSmoothingQuality);
        s.imageSmoothingEnabled = enabled;
    }
};

static void runImageBatch(dom::Canvas *dst, const DrawItem *items, size_t n) {
    g_stats.batchCalls++;
    g_stats.batchItems += n;
    size_t i = 0;
    while (i < n) {
        if (g_backend && g_batchRuns && !effects::active(dst->state)) {
            size_t k;
            {
                ScopeUs timer(g_stats.drawImageUs);
                k = g_backend->drawImageRun(dst, items + i, n - i);
            }
            if (k > 0) {
                g_stats.drawImageCalls += k;
                g_stats.gpuDrawImage += k;
                dst->version += (uint32_t)k;
                storeBlank(dst, false);
                dst->dirty = true;
                i += k;
                continue;
            }
        }
        const DrawItem &it = items[i];
        setTransform(dst, it.m[0], it.m[1], it.m[2], it.m[3], it.m[4], it.m[5]);
        dst->state.globalAlpha = it.alpha;
        dst->state.gco = it.gco;
        ItemSmoothing asked(dst->state, it.smooth);
        // A source JS could not resolve draws nothing (as ctx.drawImage).
        if (it.src && it.tint != 0xFFFFFFu) {
            // The backend never sees the part: it has no lasting identity.
            if (const dom::Canvas *part = tintedPart(it)) {
                Backend *held = g_backend;
                if (syncToCpu(dst)) {
                    g_backend = nullptr;
                    drawImage(dst, part, 0, 0, it.sw, it.sh, it.dx, it.dy, it.dw, it.dh);
                    g_backend = held;
                }
            }
        } else if (it.src)
            drawImage(dst, it.src, it.sx, it.sy, it.sw, it.sh, it.dx, it.dy, it.dw, it.dh);
        ++i;
    }
    if (n) {
        const DrawItem &it = items[n - 1];
        setTransform(dst, it.m[0], it.m[1], it.m[2], it.m[3], it.m[4], it.m[5]);
        dst->state.globalAlpha = it.alpha;
        dst->state.gco = it.gco;
    }
}

static bool g_groupAdditive = true;
void setGroupAdditive(bool on) { g_groupAdditive = on; }

static void drawOrderedBatch(dom::Canvas *dst, const DrawItem *items, size_t n);
static void drawSortedBatch(dom::Canvas *dst, const DrawItem *items, size_t n);

// The batch without what its sources do not have. False: nothing to change.
static bool clipSources(const DrawItem *items, size_t n, std::vector<DrawItem> &out) {
    if (!g_clipSources) return false;
    bool changed = false;
    for (size_t i = 0; i < n; ++i) {
        const DrawItem &it = items[i];
        if (!it.src || insideSource(it)) { if (changed) out.push_back(it); continue; }
        DrawItem cut = it;
        const bool drawn = clipSource(cut);
        if (!changed && drawn && cut.sw == it.sw && cut.sh == it.sh) continue;
        if (!changed) { out.assign(items, items + i); changed = true; }
        if (drawn) out.push_back(cut);
    }
    return changed;
}

void drawImageBatch(dom::Canvas *dst, const DrawItem *items, size_t n) {
    static std::vector<DrawItem> clipped;
    if (!effects::active(dst->state) && clipSources(items, n, clipped)) {
        drawSortedBatch(dst, clipped.data(), clipped.size());
        n -= 1;   // the context is left as the last draw asked for
        setTransform(dst, items[n].m[0], items[n].m[1], items[n].m[2], items[n].m[3], items[n].m[4], items[n].m[5]);
        dst->state.globalAlpha = items[n].alpha;
        dst->state.gco = items[n].gco;
        return;
    }
    drawSortedBatch(dst, items, n);
}

static void drawSortedBatch(dom::Canvas *dst, const DrawItem *items, size_t n) {
    static std::vector<DrawItem> grouped;
    if (g_groupAdditive && n > 2 && !effects::active(dst->state) && groupAdditive(dst, items, n, grouped)) {
        drawOrderedBatch(dst, grouped.data(), n);
        n -= 1;   // the context is left as the last draw asked for
        setTransform(dst, items[n].m[0], items[n].m[1], items[n].m[2], items[n].m[3], items[n].m[4], items[n].m[5]);
        dst->state.globalAlpha = items[n].alpha;
        dst->state.gco = items[n].gco;
        return;
    }
    drawOrderedBatch(dst, items, n);
}

static void drawOrderedBatch(dom::Canvas *dst, const DrawItem *items, size_t n) {
    settleRepaint();
    static std::vector<DrawItem> trimmed;
    trimmed.clear();
    if (g_trimDraws && !effects::active(dst->state) &&
        trimBatch(dst, items, n, g_backend && g_backend->exactQuadEdges(), trimmed)) {
        runImageBatch(dst, trimmed.data(), trimmed.size());
        n -= 1;   // the context is left as the whole batch leaves it
        setTransform(dst, items[n].m[0], items[n].m[1], items[n].m[2], items[n].m[3], items[n].m[4], items[n].m[5]);
        dst->state.globalAlpha = items[n].alpha;
        dst->state.gco = items[n].gco;
        return;
    }
    runImageBatch(dst, items, n);
}

void clearAndDrawImageBatch(dom::Canvas *dst, const ClearRect *clears, size_t clearCount,
                            const DrawItem *items, size_t n) {
    if (!dst) return;
    settleRepaint();
    if (clearCount == 0) {
        if (n > 0) drawImageBatch(dst, items, n);
        return;
    }
    static std::vector<DrawItem> clipped;
    if (n > 0 && !effects::active(dst->state) && clipSources(items, n, clipped)) {
        const DrawItem last = items[n - 1];
        clearAndDrawImageBatch(dst, clears, clearCount, clipped.data(), clipped.size());
        setTransform(dst, last.m[0], last.m[1], last.m[2], last.m[3], last.m[4], last.m[5]);
        dst->state.globalAlpha = last.alpha;
        dst->state.gco = last.gco;
        return;
    }
    if (g_backend && g_batchRuns && !effects::active(dst->state)) {
        size_t done = 0;
        bool ok = false;
        {
            ScopeUs timer(g_stats.drawImageUs);
            ok = g_backend->clearAndDrawImageRun(dst, clears, clearCount, items, n, done);
        }
        if (ok) {
            g_stats.clearRectCalls += clearCount;
            g_stats.gpuClearRect += clearCount;
            if (n > 0) {
                g_stats.batchCalls++;
                g_stats.batchItems += n;
            }
            if (done > 0) {
                g_stats.drawImageCalls += done;
                g_stats.gpuDrawImage += done;
                dst->blank = false;
            }
            dst->version += (uint32_t)(clearCount + done);
            dst->dirty = true;
            if (done < n) {
                drawImageBatch(dst, items + done, n - done);
            } else if (n > 0) {
                const DrawItem &it = items[n - 1];
                setTransform(dst, it.m[0], it.m[1], it.m[2], it.m[3], it.m[4], it.m[5]);
                dst->state.globalAlpha = it.alpha;
                dst->state.gco = it.gco;
            }
            return;
        }
    }
    for (size_t ci = 0; ci < clearCount; ++ci) {
        if (clears[ci].w > 0 && clears[ci].h > 0)
            clearRect(dst, clears[ci].x, clears[ci].y, clears[ci].w, clears[ci].h);
    }
    if (n > 0) drawImageBatch(dst, items, n);
}

// Mix of the four pixels around u, v (premultiplied), the border repeated.
static RGBA filteredPixel(const dom::Canvas *src, double u, double v) {
    const double fx = u - 0.5, fy = v - 0.5;
    const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
    const float ax = (float)(fx - x0), ay = (float)(fy - y0);
    float sum[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    for (int k = 0; k < 4; ++k) {
        const int x = std::max(0, std::min(src->width - 1, x0 + (k & 1)));
        const int y = std::max(0, std::min(src->height - 1, y0 + (k >> 1)));
        const float w = (k & 1 ? ax : 1 - ax) * (k >> 1 ? ay : 1 - ay);
        const RGBA &p = src->pixels[(size_t)y * src->width + x];
        sum[0] += p.r * w; sum[1] += p.g * w; sum[2] += p.b * w; sum[3] += p.a * w;
    }
    return {(uint8_t)sum[0], (uint8_t)sum[1], (uint8_t)sum[2], (uint8_t)sum[3]};
}

bool drawTriangles(dom::Canvas *dst, const dom::Canvas *src, const float *xyuv, size_t verts) {
    settleRepaint();
    if (!dst || !src || dst == src || effects::active(dst->state)) return false;
    ScopeUs timer(g_stats.drawImageUs);
    const CanvasStyle &s = dst->state;
    static std::vector<float> out;
    out.clear();
    const float W = (float)dst->width, H = (float)dst->height;
    for (size_t i = 0; i + 3 <= verts; i += 3) {
        float t[12];
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        bool ok = true;
        for (int k = 0; k < 3; ++k) {
            const float *p = xyuv + (i + k) * 4;
            t[k * 4] = s.m00 * p[0] + s.m10 * p[1] + s.m02;
            t[k * 4 + 1] = s.m01 * p[0] + s.m11 * p[1] + s.m12;
            t[k * 4 + 2] = p[2]; t[k * 4 + 3] = p[3];
            for (int j = 0; j < 4; ++j) ok = ok && std::isfinite(t[k * 4 + j]);
            x0 = std::min(x0, t[k * 4]); x1 = std::max(x1, t[k * 4]);
            y0 = std::min(y0, t[k * 4 + 1]); y1 = std::max(y1, t[k * 4 + 1]);
        }
        if (!ok || x1 <= 0 || y1 <= 0 || x0 >= W || y0 >= H) continue;
        out.insert(out.end(), t, t + 12);
    }
    if (out.empty() || src->width <= 0 || src->height <= 0) return true;
    g_stats.drawImageCalls++;
    dst->version++;
    if (g_backend && g_backend->drawTriangles(dst, src, out.data(), out.size() / 4)) {
        g_stats.gpuDrawImage++;
        storeBlank(dst, false);
        dst->dirty = true;
        return true;
    }
    if (!syncToCpu(dst) || !syncToCpu(const_cast<dom::Canvas *>(src))) return true;
    if (src->pixels.size() < (size_t)src->width * src->height) return true;
    // The GPU always filters. Here only where asked for, as it is slow.
    const bool smooth = s.imageSmoothingEnabled && s.imageSmoothingQuality == "high";
    for (size_t i = 0; i < out.size(); i += 12) {
        const float *a = &out[i], *b = a + 4, *c = a + 8;
        double area = ((double)b[0] - a[0]) * ((double)c[1] - a[1]) - ((double)b[1] - a[1]) * ((double)c[0] - a[0]);
        if (area == 0) continue;
        if (area < 0) { std::swap(b, c); area = -area; }
        const int minX = std::max(0, (int)std::floor(std::min({a[0], b[0], c[0]})));
        const int maxX = std::min(dst->width, (int)std::ceil(std::max({a[0], b[0], c[0]})));
        const int minY = std::max(0, (int)std::floor(std::min({a[1], b[1], c[1]})));
        const int maxY = std::min(dst->height, (int)std::ceil(std::max({a[1], b[1], c[1]})));
        // A pixel on an edge two triangles share belongs to one of them only.
        auto side = [](const float *p, const float *q, double x, double y, bool &owned) {
            const double dx = (double)q[0] - p[0], dy = (double)q[1] - p[1];
            owned = dy < 0 || (dy == 0 && dx > 0);
            return dx * (y - p[1]) - dy * (x - p[0]);
        };
        for (int yy = minY; yy < maxY; ++yy) {
            for (int xx = minX; xx < maxX; ++xx) {
                bool o0, o1, o2;
                const double w0 = side(b, c, xx + 0.5, yy + 0.5, o0);
                const double w1 = side(c, a, xx + 0.5, yy + 0.5, o1);
                const double w2 = side(a, b, xx + 0.5, yy + 0.5, o2);
                if (w0 < 0 || w1 < 0 || w2 < 0 || (w0 == 0 && !o0) || (w1 == 0 && !o1) || (w2 == 0 && !o2))
                    continue;
                if (!insideClip(dst, xx, yy)) continue;
                const double fu = (w0 * a[2] + w1 * b[2] + w2 * c[2]) / area;
                const double fv = (w0 * a[3] + w1 * b[3] + w2 * c[3]) / area;
                const int u = (int)std::floor(fu), v = (int)std::floor(fv);
                if (u < 0 || v < 0 || u >= src->width || v >= src->height) continue;
                RGBA col = straightPixel(smooth ? filteredPixel(src, fu, fv) : src->pixels[(size_t)v * src->width + u]);
                col.a = uint8_t(col.a * s.globalAlpha);
                blendPixel(px(dst, xx, yy), col, cpuGco(dst));
            }
        }
    }
    cpuModified(dst);
    return true;
}

bool drawRadialLightBatch(dom::Canvas *dst, float bgR, float bgG, float bgB,
                          const RadialLightItem *items, size_t n) {
    settleRepaint();
    if (!dst) return false;
    bool ok = false;
    if (g_backend) {
        ScopeUs timer(g_stats.fillRectUs);
        ok = g_backend->drawRadialLightBatch(dst, bgR, bgG, bgB, items, n);
    }
    if (ok) {
        g_stats.fillRectCalls += n + 1;
        g_stats.gpuFillRect += n + 1;
        dst->version += (uint32_t)(n + 1);
        storeBlank(dst, false);
        dst->dirty = true;
        return true;
    }
    // Fast C++ CPU path for small lightmap canvases (e.g. MPP_MapLight's ~60x50 darkness layer).
    const int W = dst->width, H = dst->height;
    if (W <= 0 || H <= 0 || (int64_t)W * H > 32768) return false;
    const size_t total = (size_t)W * (size_t)H;
    syncBeforeCpuMutation(dst);
    if (!tryAllocPixels(dst, total, false)) return false;
    const uint8_t br = (uint8_t)std::max(0, std::min(255, (int)(bgR * 255.0f + 0.5f)));
    const uint8_t bg = (uint8_t)std::max(0, std::min(255, (int)(bgG * 255.0f + 0.5f)));
    const uint8_t bb = (uint8_t)std::max(0, std::min(255, (int)(bgB * 255.0f + 0.5f)));
    const dom::RGBA basePx{br, bg, bb, 255};
    dom::RGBA *px = dst->pixels.data();
    for (size_t i = 0; i < total; ++i) px[i] = basePx;
    for (size_t li = 0; li < n; ++li) {
        const RadialLightItem &it = items[li];
        const float r1 = it.r1;
        if (!(r1 > 0.0f) || !(it.brightness > 0.0f)) continue;
        const float r0 = std::max(0.0f, it.r0);
        const float span = std::max(1e-4f, r1 - r0);
        const float invSpan = 1.0f / span;
        const float r1Sq = r1 * r1;
        const float sr = it.r * it.brightness * 255.0f;
        const float sg = it.g * it.brightness * 255.0f;
        const float sb = it.b * it.brightness * 255.0f;
        const int x0 = std::max(0, (int)std::floor(it.x0));
        const int y0 = std::max(0, (int)std::floor(it.y0));
        const int x1 = std::min(W, (int)std::ceil(it.x1));
        const int y1 = std::min(H, (int)std::ceil(it.y1));
        for (int y = y0; y < y1; ++y) {
            const float dy = (float)y + 0.5f - it.cy;
            const float dySq = dy * dy;
            dom::RGBA *row = px + (size_t)y * (size_t)W;
            for (int x = x0; x < x1; ++x) {
                const float dx = (float)x + 0.5f - it.cx;
                const float dSq = dx * dx + dySq;
                if (dSq >= r1Sq) continue;
                const float dist = std::sqrt(dSq);
                float t = dist <= r0 ? 1.0f : (1.0f - (dist - r0) * invSpan);
                if (t <= 0.0f) continue;
                dom::RGBA &p = row[x];
                int nr = (int)p.r + (int)(sr * t + 0.5f);
                int ng = (int)p.g + (int)(sg * t + 0.5f);
                int nb = (int)p.b + (int)(sb * t + 0.5f);
                p.r = (uint8_t)(nr > 255 ? 255 : nr);
                p.g = (uint8_t)(ng > 255 ? 255 : ng);
                p.b = (uint8_t)(nb > 255 ? 255 : nb);
            }
        }
    }
    cpuModified(dst);
    g_stats.fillRectCalls += n + 1;
    dst->version += (uint32_t)(n + 1);
    dst->dirty = true;
    return true;
}

void putImageData(dom::Canvas *c, const uint8_t *rgba, int x, int y, int w, int h) {
    settleRepaint();
    g_stats.putImageDataCalls++;
    if (!rgba || w <= 0 || h <= 0) return;

    c->version++;
    if (g_backend && g_backend->putImageData(c, rgba, x, y, w, h)) {
        g_stats.gpuPutImageData++;
        storeBlank(c, false);
        c->dirty = true;
        return;
    }

    // A put over the whole canvas replaces every pixel: reading the old ones
    // back first (GPU readback or decompressing the image copy) is wasted work,
    // and APNG frame players do it once per animation frame.
    const bool full = x == 0 && y == 0 && w == c->width && h == c->height;
    if (full) {
        syncBeforeCpuMutation(c);
        const size_t n = (size_t)c->width * (size_t)c->height;
        if (!tryAllocPixels(c, n, false)) return;
        const uint8_t *src = rgba;
        dom::RGBA *dst = c->pixels.data();
        for (size_t i = 0; i < n; ++i, src += 4)
            dst[i] = premultipliedPixel({src[0], src[1], src[2], src[3]});
    } else {
        if (!syncToCpu(c)) return;
        const int i0 = std::max(0, -x), i1 = std::min(w, c->width - x);
        const int j0 = std::max(0, -y), j1 = std::min(h, c->height - y);
        if ((size_t)c->width * c->height <= c->pixels.size()) {
            for (int j = j0; j < j1; j++) {
                const uint8_t *src = rgba + ((size_t)j * w + i0) * 4;
                dom::RGBA *dst = c->pixels.data() + (size_t)(y + j) * c->width + x + i0;
                for (int i = i0; i < i1; i++, src += 4)
                    *dst++ = premultipliedPixel({src[0], src[1], src[2], src[3]});
            }
        }
    }
    cpuModified(c);
    // The first whole-canvas put makes it an image (16-bit texture, compressed
    // copy). A canvas put again is animating: compressing every frame would
    // cost more than it saves, so it stays a plain CPU-uploaded canvas.
    if (g_backend && full && ++c->fullPuts == 1)
        g_backend->fullPutDone(c);
}

bool exactPixel(dom::Canvas *c, int x, int y, uint32_t *rgba) {
    settleRepaint();
    return c && rgba && g_backend && g_backend->exactPixel(c, x, y, rgba);
}

// Bitmap.adjustTone without the ImageData round trip, same result: each
// pixel is read as straight RGBA (as getImageData does), the tone is added
// with Uint8ClampedArray rounding and clamping, and the result is stored
// premultiplied (as putImageData does). Alpha is unchanged.
// Bitmap.adjustTone for a run of premultiplied pixels.
struct ToneRow {
    double r, g, b;
    uint8_t lutR[256], lutG[256], lutB[256];
    static uint32_t kStraightMul[256];
    static bool kStraightInit;
    ToneRow(double red, double green, double blue) : r(red), g(green), b(blue) {
        auto clampAdd = [](int v, double t) -> uint8_t {
            const double x = (double)v + t;
            if (!(x > 0)) return 0;             // also NaN
            if (x >= 255) return 255;
            return (uint8_t)std::nearbyint(x);  // round half to even, like the clamped array
        };
        for (int i = 0; i < 256; ++i) {
            lutR[i] = clampAdd(i, r);
            lutG[i] = clampAdd(i, g);
            lutB[i] = clampAdd(i, b);
        }
        // Division-free straight/premul helpers for semi-transparent window backs.
        if (!kStraightInit) {
            kStraightMul[0] = 0;
            for (uint32_t a = 1; a < 256; ++a)
                kStraightMul[a] = ((255u << 16) + (a >> 1)) / a;
            kStraightInit = true;
        }
    }
    void apply(RGBA *p, size_t count) const {
        auto mul255T = [](uint32_t v, uint32_t a) -> uint8_t {
            const uint32_t t = v * a + 128u;
            return (uint8_t)((t + (t >> 8)) >> 8);
        };
        size_t done = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        // Eight pixels at a time for a tone in whole numbers, which is what games set.
        if (g_fastTone && r == std::rint(r) && g == std::rint(g) && b == std::rint(b)) {
            const double tone[3] = {r, g, b};
            uint8x8_t up[3], down[3];
            for (int k = 0; k < 3; ++k) {
                const int t = (int)std::max(-255.0, std::min(255.0, tone[k]));
                up[k] = vdup_n_u8((uint8_t)std::max(0, t));
                down[k] = vdup_n_u8((uint8_t)std::max(0, -t));
            }
            const uint32x4_t half = vdupq_n_u32(0x8000u);
            const uint16x8_t round = vdupq_n_u16(128);
            for (; done + 8 <= count; done += 8) {
                uint8_t *at = reinterpret_cast<uint8_t *>(p + done);
                uint8x8x4_t v = vld4_u8(at);
                const uint64_t alphas = vget_lane_u64(vreinterpret_u64_u8(v.val[3]), 0);
                if (alphas == 0) continue;
                if (alphas == ~0ull) {
                    for (int k = 0; k < 3; ++k) v.val[k] = vqsub_u8(vqadd_u8(v.val[k], up[k]), down[k]);
                    vst4_u8(at, v);
                    continue;
                }
                uint32x4_t invLo, invHi;
                if (alphas == (alphas & 255u) * 0x0101010101010101ull) {   // most windowskins: one alpha
                    invLo = invHi = vdupq_n_u32(kStraightMul[alphas & 255u]);
                } else {
                    uint32_t inv[8];
                    for (int k = 0; k < 8; ++k) inv[k] = kStraightMul[p[done + k].a];
                    invLo = vld1q_u32(inv);
                    invHi = vld1q_u32(inv + 4);
                }
                for (int k = 0; k < 3; ++k) {
                    const uint16x8_t w = vmovl_u8(v.val[k]);
                    const uint32x4_t lo = vmlaq_u32(half, vmovl_u16(vget_low_u16(w)), invLo);
                    const uint32x4_t hi = vmlaq_u32(half, vmovl_u16(vget_high_u16(w)), invHi);
                    const uint8x8_t straight = vqmovn_u16(vcombine_u16(vshrn_n_u32(lo, 16), vshrn_n_u32(hi, 16)));
                    const uint8x8_t toned = vqsub_u8(vqadd_u8(straight, up[k]), down[k]);
                    const uint16x8_t t = vaddq_u16(vmull_u8(toned, v.val[3]), round);
                    v.val[k] = vshrn_n_u16(vsraq_n_u16(t, t, 8), 8);
                }
                // A pixel without alpha stays as it is.
                const uint8x8_t none = vceq_u8(v.val[3], vdup_n_u8(0));
                if (vget_lane_u64(vreinterpret_u64_u8(none), 0)) {
                    const uint8x8x4_t old = vld4_u8(at);
                    for (int k = 0; k < 3; ++k) v.val[k] = vbsl_u8(none, old.val[k], v.val[k]);
                }
                vst4_u8(at, v);
            }
        }
#endif
        for (size_t i = done; i < count; ++i) {
            const RGBA px = p[i];
            const uint32_t a = px.a;
            if (a == 255u) {
                p[i] = {lutR[px.r], lutG[px.g], lutB[px.b], 255};
            } else if (a != 0u) {
                const uint32_t inv = kStraightMul[a];
                uint32_t sr = (px.r * inv + 0x8000u) >> 16; if (sr > 255u) sr = 255u;
                uint32_t sg = (px.g * inv + 0x8000u) >> 16; if (sg > 255u) sg = 255u;
                uint32_t sb = (px.b * inv + 0x8000u) >> 16; if (sb > 255u) sb = 255u;
                p[i] = {mul255T(lutR[sr], a), mul255T(lutG[sg], a), mul255T(lutB[sb], a), (uint8_t)a};
            }
        }
    }
};
uint32_t ToneRow::kStraightMul[256];
bool ToneRow::kStraightInit = false;

void adjustTone(dom::Canvas *c, double r, double g, double b) {
    settleRepaint();
    if (c->width <= 0 || c->height <= 0 || isLazyBlank(c)) return;
    if (r == 0.0 && g == 0.0 && b == 0.0) return;
    c->version++;
    if (g_backend && g_backend->adjustTone(c, r, g, b)) {
        c->dirty = true;
        return;
    }
    if (!syncToCpu(c)) return;
    ScopeUs timer(g_stats.windowBackUs);
    ToneRow tone(r, g, b);
    tone.apply(c->pixels.data(), (size_t)c->width * c->height);
    cpuModified(c);
}

// The background of an RPG Maker MZ window in one go: the q x q gradient of the
// windowskin stretched over the canvas, its 96x96 pattern tiled over that, and
// the tone. Three passes over a large window cost the Vita three trips through
// memory for each pixel; here a row stays in the cache. False: nothing drawn.
bool windowBack(dom::Canvas *dst, dom::Canvas *skin, int q, double r, double g, double b) {
    settleRepaint();
    const CanvasStyle &s = dst->state;
    const int w = dst->width, h = dst->height;
    if (!g_fastTone || !dst->preferCpu || dst == skin || w <= 0 || h <= 0 || q <= 0 || q > 96 || skin->width < 96 ||
        skin->height < 192 || s.hasTransform || s.clipping || s.globalAlpha < 1.f || s.gco != dom::Gco::SOURCE_OVER ||
        smoothScaling(s, skin, 0, 0, q, q, w, h)) return false;
    if (!isLazyBlank(dst)) return false;   // only a canvas nothing was drawn into
    ScopeUs timer(g_stats.windowBackUs);
    dst->version++;
    if (!syncToCpu(dst)) return false;
    const RGBA *rows = nullptr;
    if (g_backend && skin->pixels.size() < (size_t)skin->width * skin->height)
        rows = g_backend->sourceRows(skin, 0, 192);
    if (!rows) {
        if (!syncToCpu(skin)) return false;
        rows = skin->pixels.data();
    }
    const ToneRow tone(r, g, b);
    const bool toned = r != 0.0 || g != 0.0 || b != 0.0;
    std::vector<int> cols((size_t)w);
    const float across = (float)q / (float)w, down = (float)q / (float)h;
    for (int x = 0; x < w; ++x) cols[(size_t)x] = std::min(skin->width - 1, (int)((x + 0.5f) * across));
    std::vector<RGBA> wide((size_t)w);
    int wideRow = -1;
    for (int y = 0; y < h; ++y) {
        const int from = (int)((y + 0.5f) * down);
        if (from != wideRow) {
            const RGBA *in = rows + (size_t)from * skin->width;
            for (int x = 0; x < w; ++x) wide[(size_t)x] = in[cols[(size_t)x]];
            wideRow = from;
        }
        RGBA *out = dst->pixels.data() + (size_t)y * w;
        std::memcpy(out, wide.data(), (size_t)w * sizeof(RGBA));
        const RGBA *pattern = rows + (size_t)(96 + y % 96) * skin->width;
        for (int x = 0; x < w; x += 96) overRow(out + x, pattern, std::min(96, w - x));
        if (toned) tone.apply(out, (size_t)w);
    }
    cpuModified(dst);
    return true;
}

void cutAlpha(dom::Canvas *c, int cut) {
    settleRepaint();
    if (c->width <= 0 || c->height <= 0 || isLazyBlank(c)) return;
    c->version++;
    if (!syncToCpu(c)) return;
    const size_t count = std::min(c->pixels.size(), (size_t)c->width * c->height);
    RGBA *p = c->pixels.data();
    for (size_t i = 0; i < count; ++i) {
        const int a = p[i].a;
        if (a == 0) p[i] = {0, 0, 0, 0};
        else if (a < cut) p[i] = {0, 0, 0, 0};
        else if (a != 255) p[i] = premultipliedPixel(straightPixel(p[i]));
    }
    cpuModified(c);
}

// Bitmap.rotateHue(offset) in-place on c->pixels without allocating JS
// ImageData or a temporary getImageData copy buffer.
void rotateHue(dom::Canvas *c, double offset) {
    settleRepaint();
    if (!c || c->width <= 0 || c->height <= 0 || isLazyBlank(c)) return;
    if (offset == 0.0 || !std::isfinite(offset)) return;
    double off = std::fmod(std::fmod(offset, 360.0) + 360.0, 360.0);
    if (off == 0.0) return;
    c->version++;
    if (!syncToCpu(c)) return;
    const size_t count = (size_t)c->width * c->height;
    if (c->pixels.size() < count) return;
    static uint32_t kStraightMul[256];
    static bool kStraightInit = false;
    if (!kStraightInit) {
        kStraightMul[0] = 0;
        for (uint32_t a = 1; a < 256; ++a)
            kStraightMul[a] = ((255u << 16) + (a >> 1)) / a;
        kStraightInit = true;
    }
    auto mul255T = [](uint32_t v, uint32_t a) -> uint8_t {
        const uint32_t t = v * a + 128u;
        return (uint8_t)((t + (t >> 8)) >> 8);
    };
    hue_rotate::Rotator rot(off);
    RGBA *p = c->pixels.data();
    for (size_t i = 0; i < count; ++i) {
        const RGBA px = p[i];
        const uint32_t a = px.a;
        if (a == 0u) continue;
        uint8_t v[3] = {px.r, px.g, px.b};
        if (a != 255u) {
            const uint32_t inv = kStraightMul[a];
            for (uint8_t &x : v) x = (uint8_t)std::min(255u, (x * inv + 0x8000u) >> 16);
        }
        const uint8_t was[3] = {v[0], v[1], v[2]};
        rot.colour(v);
        if (v[0] == was[0] && v[1] == was[1] && v[2] == was[2]) continue;
        if (a == 255u) p[i] = {v[0], v[1], v[2], 255};
        else p[i] = {mul255T(v[0], a), mul255T(v[1], a), mul255T(v[2], a), (uint8_t)a};
    }
    cpuModified(c);
}

void matrixBlit(dom::Canvas *dst, const dom::Canvas *src, const float *from, const int *to, const float *m) {
    settleRepaint();
    if (!dst || !src || dst == src || !(from[2] > 0) || !(from[3] > 0) || to[2] <= 0 || to[3] <= 0) return;
    if (!(from[0] >= -1 && from[1] >= -1 && from[0] + from[2] <= src->width + 1 && from[1] + from[3] <= src->height + 1)) return;
    for (int i = 0; i < 13; ++i) if (!std::isfinite(m[i])) return;
    if (isLazyBlank(src) && transparentSrcIsNoop(dst->state.gco)) return;
    ScopeUs timer(g_stats.drawImageUs);
    g_stats.drawImageCalls++;
    dst->version++;
    if (g_backend && g_backend->matrixBlit(dst, src, from, to, m)) {
        g_stats.gpuDrawImage++;
        storeBlank(dst, false);
        dst->dirty = true;
        return;
    }
    if (!syncToCpu(dst) || !syncToCpu(const_cast<dom::Canvas *>(src))) return;
    if (src->pixels.size() < (size_t)src->width * src->height) return;
    const float alpha = std::max(0.f, std::min(1.f, m[12] * dst->state.globalAlpha));
    const auto channel = [](const float *r, const RGBA &q) {
        const float v = r[0] * q.r + r[1] * q.g + r[2] * q.b + r[3] * 255.f;
        return (uint8_t)(std::max(0.f, std::min(255.f, v)) + 0.5f);
    };
    for (int y = std::max(0, -to[1]); y < to[3] && to[1] + y < dst->height; ++y) {
        const double v = from[1] + (y + 0.5) * from[3] / to[3];
        for (int x = std::max(0, -to[0]); x < to[2] && to[0] + x < dst->width; ++x) {
            if (!insideClip(dst, to[0] + x, to[1] + y)) continue;
            const RGBA p = filteredPixel(src, from[0] + (x + 0.5) * from[2] / to[2], v);
            if (!p.a) continue;
            const RGBA q = p.a == 255 ? p : straightPixel(p);
            const RGBA o = {channel(m, q), channel(m + 4, q), channel(m + 8, q), (uint8_t)(p.a * alpha + 0.5f)};
            blendPixel(px(dst, to[0] + x, to[1] + y), o, cpuGco(dst));
        }
    }
    cpuModified(dst);
}

void tintBlit(dom::Canvas *dst, const dom::Canvas *src,
              int sx, int sy, int sw, int sh,
              int br, int bg, int bb, int ba,
              int tr, int tg, int tb, int tgray) {
    settleRepaint();
    if (!dst || !src || sw <= 0 || sh <= 0 ||
        dst->width <= 0 || dst->height <= 0) return;
    if (dst == src && (sx != 0 || sy != 0)) return;
    dst->version++;
    if (g_backend && g_backend->tintBlit(dst, src, sx, sy, sw, sh,
                                         br, bg, bb, ba, tr, tg, tb, tgray)) {
        storeBlank(dst, false);
        dst->dirty = true;
        return;
    }

    const int copyW = std::min(sw, dst->width);
    const int copyH = std::min(sh, dst->height);
    if (copyW <= 0 || copyH <= 0) return;

    const RGBA *srcRows = nullptr;
    int rowLo = 0, rowHi = src->height;
    if (dst == src) {
        if (!syncToCpu(dst)) return;
        srcRows = dst->pixels.data();
    } else {
        const size_t srcCount = (size_t)std::max(0, src->width) * std::max(0, src->height);
        const int lo = std::max(0, sy), hi = std::min(src->height, sy + copyH);
        if (g_backend && hi > lo && src->pixels.size() < srcCount &&
            srcCount * sizeof(RGBA) >= (64u << 10)) {
            srcRows = g_backend->sourceRows(src, lo, hi - lo);
            if (srcRows) { rowLo = lo; rowHi = hi; }
        }
        if (!srcRows) {
            if (!syncToCpu(const_cast<dom::Canvas *>(src))) return;
            srcRows = src->pixels.data();
        }
        // Overwrites the target rect without reading old dst pixels back from GPU.
        const size_t dstCount = (size_t)dst->width * dst->height;
        if (dst->pixels.size() < dstCount && !tryAllocPixels(dst, dstCount, true)) return;
    }

    const int baClamped = std::max(0, std::min(255, ba));
    const int brClamped = std::max(0, std::min(255, br));
    const int bgClamped = std::max(0, std::min(255, bg));
    const int bbClamped = std::max(0, std::min(255, bb));
    const int grayClamped = std::max(0, std::min(255, tgray));
    const float alpha = baClamped / 255.0f;
    const float invAlpha = 1.0f - alpha;

    uint8_t lutR[256], lutG[256], lutB[256];
    for (int v = 0; v < 256; ++v) {
        int rr = v + tr; rr = rr < 0 ? 0 : (rr > 255 ? 255 : rr);
        int gg = v + tg; gg = gg < 0 ? 0 : (gg > 255 ? 255 : gg);
        int bbv = v + tb; bbv = bbv < 0 ? 0 : (bbv > 255 ? 255 : bbv);
        if (baClamped > 0) {
            rr = (int)(rr * invAlpha + brClamped * alpha + 0.5f);
            gg = (int)(gg * invAlpha + bgClamped * alpha + 0.5f);
            bbv = (int)(bbv * invAlpha + bbClamped * alpha + 0.5f);
            if (rr > 255) rr = 255;
            if (gg > 255) gg = 255;
            if (bbv > 255) bbv = 255;
        }
        lutR[v] = (uint8_t)rr;
        lutG[v] = (uint8_t)gg;
        lutB[v] = (uint8_t)bbv;
    }

    const int srcW = src->width;
    const int dstW = dst->width;
    RGBA *dstPixels = dst->pixels.data();
    const bool hasGray = grayClamped > 0;
    const int invGray = 255 - grayClamped;

    for (int yy = 0; yy < copyH; ++yy) {
        RGBA *drow = dstPixels + (size_t)yy * dstW;
        const int srcY = sy + yy;
        if (srcY < rowLo || srcY >= rowHi) {
            std::memset(drow, 0, (size_t)copyW * sizeof(RGBA));
            continue;
        }
        const RGBA *srow = srcRows + (size_t)(srcY - rowLo) * srcW;
        if (!hasGray) {
            for (int xx = 0; xx < copyW; ++xx) {
                const int srcX = sx + xx;
                if (srcX < 0 || srcX >= srcW) {
                    drow[xx] = {0, 0, 0, 0};
                    continue;
                }
                const RGBA sp = srow[srcX];
                if (sp.a == 0) {
                    drow[xx] = {0, 0, 0, 0};
                } else if (sp.a == 255) {
                    drow[xx] = {lutR[sp.r], lutG[sp.g], lutB[sp.b], 255};
                } else {
                    RGBA q = straightPixel(sp);
                    q.r = lutR[q.r];
                    q.g = lutG[q.g];
                    q.b = lutB[q.b];
                    drow[xx] = premultipliedPixel(q);
                }
            }
        } else {
            for (int xx = 0; xx < copyW; ++xx) {
                const int srcX = sx + xx;
                if (srcX < 0 || srcX >= srcW) {
                    drow[xx] = {0, 0, 0, 0};
                    continue;
                }
                const RGBA sp = srow[srcX];
                if (sp.a == 0) {
                    drow[xx] = {0, 0, 0, 0};
                    continue;
                }
                RGBA q = (sp.a == 255) ? sp : straightPixel(sp);
                const int lum = (q.r * 77 + q.g * 150 + q.b * 29) >> 8;
                const int dr = (q.r * invGray + lum * grayClamped + 128) >> 8;
                const int dg = (q.g * invGray + lum * grayClamped + 128) >> 8;
                const int db = (q.b * invGray + lum * grayClamped + 128) >> 8;
                q.r = lutR[dr > 255 ? 255 : dr];
                q.g = lutG[dg > 255 ? 255 : dg];
                q.b = lutB[db > 255 ? 255 : db];
                drow[xx] = (sp.a == 255) ? q : premultipliedPixel(q);
            }
        }
    }
    if (copyW < dstW) {
        for (int yy = 0; yy < copyH; ++yy)
            std::memset(dstPixels + (size_t)yy * dstW + copyW, 0, (size_t)(dstW - copyW) * sizeof(RGBA));
    }
    if (copyH < dst->height) {
        std::memset(dstPixels + (size_t)copyH * dstW, 0, (size_t)(dst->height - copyH) * dstW * sizeof(RGBA));
    }
    cpuModified(dst);
}

static void readImageData(dom::Canvas *c, int x, int y, int w, int h, uint8_t *out);

void getImageData(dom::Canvas *c, int x, int y, int w, int h, uint8_t *out) {
    settleRepaint();
    if (w != 1 || h != 1) return readImageData(c, x, y, w, h, out);
    if (c->readPixelVersion != c->version || c->readPixelW != c->width ||
        c->readPixelH != c->height) {
        c->readPixelCount = c->readPixelNext = 0;
        c->readPixelVersion = c->version;
        c->readPixelW = c->width;
        c->readPixelH = c->height;
    }
    for (int i = 0; i < c->readPixelCount; ++i) {
        const dom::Canvas::ReadPixel &p = c->readPixels[i];
        if (p.x != x || p.y != y) continue;
#ifdef HRPG_CHECK_READ_PIXELS
        uint8_t now[4];
        readImageData(c, x, y, 1, 1, now);
        if (std::memcmp(now, p.rgba, 4) != 0) {
            std::fprintf(stderr, "[read-pixel] STALE %d,%d of %dx%d\n", x, y, c->width, c->height);
            std::abort();
        }
#endif
        std::memcpy(out, p.rgba, 4);
        return;
    }
    readImageData(c, x, y, 1, 1, out);
    if (c->readPixelVersion != c->version) return;
    dom::Canvas::ReadPixel &p = c->readPixels[c->readPixelNext];
    p.x = x;
    p.y = y;
    std::memcpy(p.rgba, out, 4);
    c->readPixelNext = (uint8_t)((c->readPixelNext + 1) % 8);
    if (c->readPixelCount < 8) ++c->readPixelCount;
}

static void readImageData(dom::Canvas *c, int x, int y, int w, int h, uint8_t *out) {
    if (isLazyBlank(c)) {
        if (w > 0 && h > 0) std::memset(out, 0, (size_t)w * (size_t)h * 4u);
        return;
    }
    const double rbStart = g_readbackObserver ? readbackNowMs() : 0;
    if (g_backend && g_backend->readPixels(c, x, y, w, h, out)) {
        if (g_readbackObserver) g_readbackObserver(w, h, readbackNowMs() - rbStart, false);
        for (int i = 0; i < w * h; ++i) {
            RGBA p = straightPixel({out[i*4], out[i*4+1], out[i*4+2], out[i*4+3]});
            out[i*4] = p.r; out[i*4+1] = p.g; out[i*4+2] = p.b;
        }
        g_stats.partialReadbacks++;
        g_stats.readbackPixels += (uint64_t)std::max(0, w) * std::max(0, h);
        noteReadBack(c);
        return;
    }
    if (!syncToCpu(c)) {
        if (w > 0 && h > 0) std::memset(out, 0, (size_t)w * (size_t)h * 4u);
        return;
    }
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int sx = x + i, sy = y + j;
            uint8_t *p = out + ((size_t)j * w + i) * 4;
            if (sx < 0 || sy < 0 || sx >= c->width || sy >= c->height) {
                p[0] = p[1] = p[2] = p[3] = 0;
            } else {
                const RGBA q = straightPixel(px(c, sx, sy));
                p[0] = q.r; p[1] = q.g; p[2] = q.b; p[3] = q.a;
            }
        }
}

// Atomic by design: the family is registered ONLY once valid TTF bytes are in
// hand and stbtt_InitFont() accepted them. Registering first and bailing out
// later (missing or unreadable file) leaves an empty atlas in g_fonts that
// getPack() will pack from -- stb_truetype then walks off the end of the empty
// buffer and the process takes a data abort. A font that fails to load must be
// indistinguishable from a font that was never declared.
void loadFont(const std::string &family, const std::string &ttfPath) {
    auto existing = g_fonts.find(family);
    if (existing != g_fonts.end() && !existing->second.ttf.empty()) return; // already loaded

    std::vector<uint8_t> bytes = font_file::read(ttfPath);

    stbtt_fontinfo probe;
    if (bytes.size() > 64 && stbtt_InitFont(&probe, bytes.data(), 0)) {
        FontAtlas &atlas = g_fonts[family];
        atlas.ttf.swap(bytes);
        atlas.font = probe;
        atlas.packs.clear();
        atlas.advEm.clear();
        for (int ch = 32; ch <= 126; ++ch) {
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&atlas.font, ch, &adv, &lsb);
            atlas.hAdvance[ch - 32] = adv;
            atlas.noAscii[ch - 32] = !stbtt_FindGlyphIndex(&atlas.font, ch);
        }
        ++g_fontCacheGen;
        g_fontLoaded[family] = true;
        logCA("[font] '%s' <- %s (%u bytes)\n", family.c_str(), ttfPath.c_str(),
              (unsigned)atlas.ttf.size());
        return;
    }
    g_fonts.erase(family);
    ++g_fontCacheGen;
    g_fontLoaded[family] = false;
    logCA("[font] '%s' FAILED from '%s' -- left unregistered (no partial font)\n",
          family.c_str(), ttfPath.c_str());
}

void declareFont(const std::string &family, const std::string &path) {
    if (isFontLoaded(family)) return;
    std::string key = family;   // family names ignore case
    for (char &c : key) if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
    g_declaredFonts[key] = path;
    ++g_fontCacheGen;
}

bool loadCssFonts(const std::string &dir) {
    std::string css;
    if (FILE *f = fopen((dir + "gamefont.css").c_str(), "rb")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) css.append(buf, n);
        fclose(f);
    }
    for (const font_file::Face &face : font_file::cssFaces(css)) {
        if (face.family == "GameFont") loadFont(face.family, dir + face.url);
        else declareFont(face.family, dir + face.url);
    }
    return isFontLoaded("GameFont");
}

void addFallbackFont(const std::string &path) {
    FallbackGuard guard;
    for (const FallbackFont &f : g_fallbacks) if (f.path == path) return;
    FallbackFont f;
    f.path = path;
    g_fallbacks.push_back(std::move(f));
    ++g_fontCacheGen;
}

size_t trimFallbackFonts(size_t wantBytes) {
    FallbackGuard guard(true); // non-blocking for vita_mem::reclaimCaches
    if (!guard.locked) return 0;
    size_t freed = 0;
    for (FallbackFont &f : g_fallbacks) {
        if (f.ttf.empty()) continue;
        freed += f.ttf.size();
        std::vector<uint8_t>().swap(f.ttf);
        if (wantBytes > 0 && freed >= wantBytes) break;
    }
    if (freed > 0) {
        logCA("[font] reclaim trimmed fallback TTFs: %u KB\n", (unsigned)(freed >> 10));
    }
    return freed;
}

bool isFontLoaded(const std::string &family) {
    auto it = g_fontLoaded.find(family);
    return it != g_fontLoaded.end() && it->second;
}

namespace {
// (Re)start a pack at dim x dim with ASCII in it; the context stays open
// for characters packed later.
bool onGrid(float y, float grid) {
    return std::fabs(y - std::round(y / grid) * grid) <= grid * 0.05f;
}

// Font units between two rows of a pixel font: every ASCII outline is made of
// straight lines between rows an even part of the em apart (give or take a
// drawing slip). 0 for any other font.
float pixelGrid(FontAtlas &atlas) {
    if (atlas.grid >= 0.f) return atlas.grid;
    atlas.grid = 0.f;
    std::vector<int> rows;
    for (int ch = 33; ch <= 126; ch++) {
        stbtt_vertex *v = nullptr;
        const int n = stbtt_GetCodepointShape(&atlas.font, ch, &v);
        bool straight = true;
        for (int i = 0; i < n && straight; i++) {
            straight = v[i].type == STBTT_vmove || v[i].type == STBTT_vline;
            rows.push_back(v[i].y);
        }
        stbtt_FreeShape(&atlas.font, v);
        if (!straight) return 0.f;
    }
    if (rows.empty()) return 0.f;
    const float em = 1.f / stbtt_ScaleForMappingEmToPixels(&atlas.font, 1.f);
    for (int parts = 5; parts <= 64; parts++) {
        const float grid = em / parts;
        if (std::all_of(rows.begin(), rows.end(), [grid](int y) { return onGrid((float)y, grid); })) {
            atlas.grid = grid;
            break;
        }
    }
    return atlas.grid;
}

// Draw a packed pixel-font glyph again with its rows on whole pixels, as the
// font hinting of a PC browser does. Without it a flat stroke is spread over
// two faint rows, which pixel-font plugins then clear (#103).
void fitPixelRows(FontAtlas &atlas, GlyphPack &pack, uint32_t cp, const stbtt_packedchar &pc) {
    const float grid = pixelGrid(atlas);
    if (!(grid > 0.f) || pack.size > 128.f) return;
    const float scale = stbtt_ScaleForMappingEmToPixels(&atlas.font, pack.size);
    const float row = grid * scale;
    if (row < 1.f || std::fabs(row - std::round(row)) < 1e-3f) return;
    const int w = pc.x1 - pc.x0, h = pc.y1 - pc.y0, over = pack.over;
    if (w < over || h < over) return;
    const int glyph = stbtt_FindGlyphIndex(&atlas.font, (int)cp);
    stbtt_vertex *v = nullptr;
    const int n = stbtt_GetGlyphShape(&atlas.font, glyph, &v);
    bool fits = n > 0;
    for (int i = 0; i < n && fits; i++)
        fits = (v[i].type == STBTT_vmove || v[i].type == STBTT_vline) && onGrid(v[i].y, grid);
    if (fits) {
        // Halves go towards the baseline: that stays inside the packed box.
        for (int i = 0; i < n; i++) {
            const float y = std::fabs(std::round(v[i].y / grid)) * row, snapped = std::ceil(y - 0.5f - 1e-3f);
            v[i].y = (stbtt_vertex_type)((v[i].y < 0 ? -snapped : snapped) * 64.f);
        }
        int x0, y0, x1, y1;
        stbtt_GetGlyphBitmapBox(&atlas.font, glyph, scale * over, scale * over, &x0, &y0, &x1, &y1);
        uint8_t *dst = pack.bitmap.data() + (size_t)pc.y0 * pack.atlasW + pc.x0;
        for (int y = 0; y < h; y++) memset(dst + (size_t)y * pack.atlasW, 0, w);
        stbtt__bitmap bm;
        bm.w = w - over + 1; bm.h = h - over + 1; bm.stride = pack.atlasW; bm.pixels = dst;
        stbtt_Rasterize(&bm, 0.35f, v, n, scale * over, over / 64.f, 0, 0, x0, y0, 1, atlas.font.userdata);
        if (over > 1) {
            stbtt__h_prefilter(dst, w, h, pack.atlasW, over);
            stbtt__v_prefilter(dst, w, h, pack.atlasW, over);
        }
    }
    stbtt_FreeShape(&atlas.font, v);
}

// A font size's 95 letters cost the Vita tens of milliseconds, and a menu brings
// several sizes at once; most of their letters are never drawn.
static stbtt_pack_range asciiRange(GlyphPack &pack, int first, int count) {
    stbtt_pack_range range{};
    range.first_unicode_codepoint_in_range = 32 + first;
    range.num_chars = count;
    range.chardata_for_range = pack.chars + first;
    range.font_size = STBTT_POINT_SIZE(pack.size);
    range.h_oversample = range.v_oversample = (unsigned char)pack.over;
    return range;
}

static void drawAscii(FontAtlas &atlas, GlyphPack &pack, int i) {
    ScopeUs timer(g_stats.glyphUs);
    pack.todo[i] = false;
    if (!pack.open) return;
    stbtt_pack_range range = asciiRange(pack, i, 1);
    stbtt_PackFontRangesRenderIntoRects(&pack.pc, &atlas.font, &range, 1, &pack.places[i]);
    const stbtt_packedchar &pc = pack.chars[i];
    if (i > 0) fitPixelRows(atlas, pack, 32 + i, pc);
    if (pack.dirtyY1 <= pack.dirtyY0) { pack.dirtyY0 = pc.y0; pack.dirtyY1 = pc.y1; }
    pack.dirtyY0 = std::min<int>(pack.dirtyY0, pc.y0);
    pack.dirtyY1 = std::max<int>(pack.dirtyY1, pc.y1);
}

// An ASCII character of the pack's own font. The digits come together: numbers
// change all the time, and each new glyph means an upload.
static const stbtt_packedchar *asciiGlyph(FontAtlas &atlas, GlyphPack &pack, uint32_t cp) {
    const int i = (int)cp - 32;
    if (pack.todo[i]) {
        if (cp >= '0' && cp <= '9') {
            for (int d = '0' - 32; d <= '9' - 32; d++) if (pack.todo[d]) drawAscii(atlas, pack, d);
        } else drawAscii(atlas, pack, i);
    }
    return &pack.chars[i];
}

bool packAscii(FontAtlas &atlas, GlyphPack &pack, int dim) {
    ScopeUs timer(g_stats.glyphUs);
    if (pack.open) { stbtt_PackEnd(&pack.pc); pack.open = false; }
    pack.atlasW = pack.atlasH = dim;
    pack.bitmap.assign((size_t)dim * dim, 0);
    memset(pack.chars, 0, sizeof(pack.chars));
    pack.extra.clear();
    stbtt_PackBegin(&pack.pc, pack.bitmap.data(), pack.atlasW, pack.atlasH, 0, 1, nullptr);
    pack.open = true;
    stbtt_PackSetOversampling(&pack.pc, pack.over, pack.over);
    // Canvas/CSS px sizes scale the font em square, not the font's full
    // ascender-to-descender height. STBTT_POINT_SIZE selects em mapping.
    int ok = 1;
    memset(pack.todo, 0, sizeof(pack.todo));
    if (g_lazyGlyphs) {
        stbtt_pack_range range = asciiRange(pack, 0, 95);
        stbtt_PackFontRangesGatherRects(&pack.pc, &atlas.font, &range, 1, pack.places);
        stbtt_PackFontRangesPackRects(&pack.pc, pack.places, 95);
        for (const stbrp_rect &p : pack.places)
            if (p.w != 0 && p.h != 0 && !p.was_packed) ok = 0;
        for (int i = 0; i < 95; i++) pack.todo[i] = ok && atlas.ownAscii(32 + i);
    } else {
        ok = stbtt_PackFontRange(&pack.pc, atlas.ttf.data(), 0, STBTT_POINT_SIZE(pack.size),
                                 32, 95, pack.chars);
        if (ok)
            for (int ch = 33; ch <= 126; ch++) fitPixelRows(atlas, pack, ch, pack.chars[ch - 32]);
    }
    pack.rebuilt = true;
    pack.dirtyY0 = pack.dirtyY1 = 0;
    return ok != 0;
}

// lazily build a pack for (atlas, size)
GlyphPack *getPackForAtlas(FontAtlas &atlas, const char *familyLabel, float size) {
    // Belt and braces: never hand stb_truetype a buffer that cannot hold a font.
    if (atlas.ttf.size() < 64) {
        logCA("[font] pack refused for '%s': no font bytes\n", familyLabel);
        return nullptr;
    }
    static FontAtlas *s_lastAtlas = nullptr;
    static float s_lastSize = -1.f;
    static uint32_t s_lastGen = 0;
    static GlyphPack *s_lastPack = nullptr;
    if (s_lastPack && s_lastGen == g_fontCacheGen && s_lastAtlas == &atlas && s_lastSize == size)
        return s_lastPack;

    auto it = atlas.packs.find(size);
    if (it != atlas.packs.end()) {
        s_lastAtlas = &atlas; s_lastSize = size; s_lastGen = g_fontCacheGen; s_lastPack = &it->second;
        return &it->second;
    }
    GlyphPack &pack = atlas.packs[size];
    pack.size = size;
    // Big title fonts (e.g. 72 px) did not fit a fixed 512x512 atlas with 2x
    // oversampling: stb stopped packing part-way and later letters were
    // simply missing (Felvidek's title showed only "F"). Large sizes do not
    // need oversampling, and the atlas grows until every glyph fits.
    const int over = size > 36.f ? 1 : 2;
    pack.over = over;
    for (int dim = 512; dim <= 2048; dim *= 2) {
        if (packAscii(atlas, pack, dim)) break;
        logCA("[font] '%s' %.1fpx did not fit a %dx%d atlas, growing\n",
              familyLabel, size, dim, dim);
    }
    s_lastAtlas = &atlas; s_lastSize = size; s_lastGen = g_fontCacheGen; s_lastPack = &pack;
    return &pack;
}

// Next UTF-8 codepoint of s at i (advances i); malformed bytes read as U+FFFD.
uint32_t nextCodepoint(const std::string &s, size_t &i) {
    const unsigned char c0 = (unsigned char)s[i++];
    if (c0 < 0x80) return c0;
    int n = c0 >= 0xF0 ? 3 : c0 >= 0xE0 ? 2 : c0 >= 0xC0 ? 1 : -1;
    if (n < 0) return 0xFFFD;
    uint32_t cp = c0 & (0x3F >> n);
    for (int k = 0; k < n; k++) {
        if (i >= s.size() || ((unsigned char)s[i] & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | ((unsigned char)s[i++] & 0x3F);
    }
    return cp;
}

// The font that draws cp for a text in `atlas`: the font itself, another
// font the game loaded, then the fallback list. Null when none has it.
// Caller must hold FallbackGuard while dereferencing the returned pointers.
const stbtt_fontinfo *glyphSource(FontAtlas &atlas, uint32_t cp, const uint8_t **data) {
    // Characters no font has, until another font is registered.
    static std::unordered_set<uint32_t> nowhere;
    static uint32_t nowhereGen = 0;
    if (nowhereGen != g_fontCacheGen) { nowhere.clear(); nowhereGen = g_fontCacheGen; }
    if (nowhere.count(cp)) return nullptr;
    if (stbtt_FindGlyphIndex(&atlas.font, (int)cp)) { *data = atlas.ttf.data(); return &atlas.font; }
    for (auto &kv : g_fonts) {
        FontAtlas &o = kv.second;
        if (&o == &atlas || o.ttf.empty()) continue;
        if (stbtt_FindGlyphIndex(&o.font, (int)cp)) { *data = o.ttf.data(); return &o.font; }
    }
    for (FallbackFont &f : g_fallbacks) {
        if (f.unusable || f.misses.count(cp)) continue;
    again:
        bool justLoaded = false;
        if (f.ttf.empty()) {
            if (!f.cmapTried) { f.cmapTried = true; readCmap(f); }
            if (!f.cmap.empty() && !cmapHas(f, cp)) { f.misses.insert(cp); continue; }
            const bool few = loadFewGlyphs(f);
            FILE *fp = few ? nullptr : fopen(f.path.c_str(), "rb");
            if (fp) {
                fseek(fp, 0, SEEK_END);
                const long sz = ftell(fp);
                fseek(fp, 0, SEEK_SET);
                if (sz > 64) {
                    f.ttf.resize((size_t)sz);
                    if (sz != (long)fread(f.ttf.data(), 1, sz, fp)) f.ttf.clear();
                }
                fclose(fp);
            }
            const int off = f.ttf.size() > 64 ? stbtt_GetFontOffsetForIndex(f.ttf.data(), 0) : -1;
            if (off < 0 || !stbtt_InitFont(&f.font, f.ttf.data(), off)) {
                std::vector<uint8_t>().swap(f.ttf);
                if (f.few) { f.few = false; f.wholeOnly = true; goto again; }
                f.unusable = true;
                logCA("[font] fallback unusable: %s\n", f.path.c_str());
                continue;
            }
            justLoaded = true;
            logCA("[font] fallback loaded for U+%04X: %s (%u KB)\n", (unsigned)cp,
                  f.path.c_str(), (unsigned)(f.ttf.size() >> 10));
        }
        if (stbtt_FindGlyphIndex(&f.font, (int)cp)) {
            if (f.few && !needGlyph(f, cp)) {
                std::vector<uint8_t>().swap(f.ttf);
                f.few = false;
                f.wholeOnly = true;
                goto again;
            }
            f.lastUse = ++g_fallbackUseSeq;
            evictFallbackBudgetLocked(&f);
            *data = f.ttf.data();
            return &f.font;
        }
        f.misses.insert(cp);
        // Do not keep a multi-MB fallback pinned in RAM when it lacks the glyph.
        if (justLoaded && f.ttf.size() > (2u << 20)) {
            std::vector<uint8_t>().swap(f.ttf);
        }
    }
    nowhere.insert(cp);
    return nullptr;
}

// Advance of a non-ASCII character in ems (NaN: no font has it).
float advanceEm(FontAtlas &atlas, uint32_t cp) {
    auto it = atlas.advEm.find(cp);
    if (it != atlas.advEm.end()) return it->second;
    FallbackGuard guard;
    const uint8_t *data = nullptr;
    const stbtt_fontinfo *f = nullptr;
    float v = NAN;
    if (cp == ' ') {
        // The game's other font decides, as in MZ's font lists; without one,
        // a quarter em, the usual width of a space (#110).
        for (auto &kv : g_fonts)
            if (!kv.second.ttf.empty() && stbtt_FindGlyphIndex(&kv.second.font, ' ')) { f = &kv.second.font; break; }
        if (!f) return 0.25f;
    } else f = glyphSource(atlas, cp, &data);
    if (f) {
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(f, (int)cp, &adv, &lsb);
        v = adv * stbtt_ScaleForMappingEmToPixels(f, 1.f);
    } else {
        static int missLogged = 0;
        if (missLogged++ < 20) logCA("[font] no font has U+%04X\n", (unsigned)cp);
    }
    atlas.advEm[cp] = v;
    return v;
}

// Pack cp into the pack (growing or restarting the atlas when full).
const stbtt_packedchar *packedGlyph(FontAtlas &atlas, GlyphPack &pack, uint32_t cp) {
    auto it = pack.extra.find(cp);
    if (it != pack.extra.end()) return &it->second;
    if (!pack.open) return nullptr;
    FallbackGuard guard;
    for (int attempt = 0; attempt < 3; attempt++) {
        const uint8_t *data = nullptr;
        if (!glyphSource(atlas, cp, &data)) return nullptr;
        stbtt_packedchar pc{};
        if (stbtt_PackFontRange(&pack.pc, data, 0, STBTT_POINT_SIZE(pack.size), (int)cp, 1, &pc)) {
            if (data == atlas.ttf.data()) fitPixelRows(atlas, pack, cp, pc);
            if (pack.dirtyY1 <= pack.dirtyY0) { pack.dirtyY0 = pc.y0; pack.dirtyY1 = pc.y1; }
            else {
                if (pc.y0 < pack.dirtyY0) pack.dirtyY0 = pc.y0;
                if (pc.y1 > pack.dirtyY1) pack.dirtyY1 = pc.y1;
            }
            auto ins = pack.extra.emplace(cp, pc);
            pack.extraOrder.push_back(cp);
            return &ins.first->second;
        }
        // Full: a bigger atlas with every glyph so far, or at the size cap a
        // fresh one that keeps only ASCII (the rest re-pack as drawn).
        const int dim = pack.atlasW < 2048 ? pack.atlasW * 2 : 2048;
        std::vector<uint32_t> keep;
        if (dim > pack.atlasW) keep.swap(pack.extraOrder);
        pack.extraOrder.clear();
        logCA("[font] %.1fpx glyph atlas full (%dx%d, %u extra), now %dx%d\n", pack.size,
              pack.atlasW, pack.atlasH, (unsigned)pack.extra.size(), dim, dim);
        packAscii(atlas, pack, dim);
        for (uint32_t k : keep) {
            const uint8_t *d2 = nullptr;
            if (!glyphSource(atlas, k, &d2)) continue;
            stbtt_packedchar pk{};
            if (!stbtt_PackFontRange(&pack.pc, d2, 0, STBTT_POINT_SIZE(pack.size), (int)k, 1, &pk)) break;
            if (d2 == atlas.ttf.data()) fitPixelRows(atlas, pack, k, pk);
            pack.extra.emplace(k, pk);
            pack.extraOrder.push_back(k);
        }
    }
    return nullptr;
}

// Spreads coverage by a disc of radius r: out(p) = max of in(q) near p.
// Eight pixels of the disc at a time (NEON on the Vita), in a sheet with a
// border as wide as the disc, so that nothing has to be cut off at the edges.
void spread(const std::vector<uint8_t> &in, std::vector<uint8_t> &out, int w, int h, float r) {
    typedef uint16_t Eight __attribute__((vector_size(16)));
    const int n = (int)std::ceil(r + 1.f) - 1;
    const int side = 2 * n + 1, blocks = (side + 7) / 8;
    static std::vector<uint16_t> disc, sheet;
    static float discRadius = -1.f;
    if (discRadius != r) {
        discRadius = r;
        disc.assign((size_t)side * blocks * 8, 0);
        for (int y = -n; y <= n; y++)
            for (int x = -n; x <= n; x++) {
                const float cover = r + 1.f - std::sqrt((float)(x * x + y * y));
                disc[(size_t)(y + n) * blocks * 8 + x + n] =
                    (uint16_t)(std::max(0.f, std::min(1.f, cover)) * 256.f);
            }
    }
    const size_t stride = (size_t)w + blocks * 8;
    sheet.assign(stride * (h + 2 * n), 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int v = in[(size_t)y * w + x];
            if (!v) continue;
            // Pixels inside a covered area reach nothing its border does not. The
            // sheet's own edge is no border: a glyph has more empty pixels around
            // it than the disc reaches, and those are all covered or all clear.
            const uint8_t *at = &in[(size_t)y * w + x];
            if (!g_outlineEdge && (x == 0 || y == 0 || x == w - 1 || y == h - 1)) {
                // the old way: every pixel of the edge spreads
            } else if ((x == 0 || at[-1] >= v) && (x == w - 1 || at[1] >= v) &&
                (y == 0 || at[-w] >= v) && (y == h - 1 || at[w] >= v)) continue;
            const uint16_t *k = disc.data();
            uint16_t *row = &sheet[(size_t)y * stride + x];
            for (int j = 0; j < side; j++, row += stride)
                for (int i = 0; i < blocks; i++, k += 8) {
                    Eight c, o;
                    std::memcpy(&c, k, sizeof c);
                    std::memcpy(&o, row + i * 8, sizeof o);
                    c = (c * (uint16_t)v) >> 8;   // at most 255 * 256
                    o = c > o ? c : o;
                    std::memcpy(row + i * 8, &o, sizeof o);
                }
        }
    out.resize((size_t)w * h);
    for (int y = 0; y < h; y++) {
        const uint16_t *row = &sheet[(size_t)(y + n) * stride + n];
        for (int x = 0; x < w; x++)
            out[(size_t)y * w + x] = std::max(in[(size_t)y * w + x], (uint8_t)row[x]);
    }
}

// The outline of a glyph of `pack`: everything within half the line width of
// its edge, on both sides, as strokeText draws it.
const OutlinePack::Cell *outlinedGlyph(const GlyphPack &pack, OutlinePack &o, uint32_t cp,
                                       const stbtt_packedchar &g) {
    auto it = o.cells.find(cp);
    if (it != o.cells.end()) return &it->second;
    ScopeUs timer(g_stats.outlineUs);
    OutlinePack::Cell cell;
    const int gw = g.x1 - g.x0, gh = g.y1 - g.y0;
    cell.w = gw + 2 * o.pad;
    cell.h = gh + 2 * o.pad;
    if (gw <= 0 || gh <= 0) return nullptr;
    if (o.x + cell.w > o.atlasW) { o.x = 0; o.y += o.rowH + 1; o.rowH = 0; }
    if (o.bitmap.empty() || o.y + cell.h > o.atlasH || cell.w > o.atlasW) {
        // Full: start again, larger up to a cap. Outlines come back as drawn.
        if (!o.bitmap.empty() && o.atlasH < 2048) o.atlasW = o.atlasH = o.atlasH * 2;
        if (cell.w > o.atlasW || cell.h > o.atlasH) return nullptr;
        o.bitmap.assign((size_t)o.atlasW * o.atlasH, 0);
        o.cells.clear();
        o.x = o.y = o.rowH = 0;
        o.rebuilt = true;
    }
    cell.x = o.x;
    cell.y = o.y;
    o.x += cell.w + 1;
    o.rowH = std::max(o.rowH, cell.h);

    const size_t count = (size_t)cell.w * cell.h;
    static std::vector<uint8_t> in, outer, inner;
    in.assign(count, 0);
    for (int y = 0; y < gh; y++)
        std::memcpy(&in[(size_t)(y + o.pad) * cell.w + o.pad],
                    &pack.bitmap[(size_t)(g.y0 + y) * pack.atlasW + g.x0], (size_t)gw);
    spread(in, outer, cell.w, cell.h, o.radius);
    for (uint8_t &v : in) v = (uint8_t)(255 - v);
    spread(in, inner, cell.w, cell.h, o.radius);
    for (int y = 0; y < cell.h; y++)
        for (int x = 0; x < cell.w; x++) {
            const size_t i = (size_t)y * cell.w + x;
            o.bitmap[(size_t)(cell.y + y) * o.atlasW + cell.x + x] = std::min(outer[i], inner[i]);
        }
    if (o.dirtyY1 <= o.dirtyY0) { o.dirtyY0 = cell.y; o.dirtyY1 = cell.y + cell.h; }
    o.dirtyY0 = std::min(o.dirtyY0, cell.y);
    o.dirtyY1 = std::max(o.dirtyY1, cell.y + cell.h);
    return &o.cells.emplace(cp, cell).first->second;
}

// Points the run at a pack's bitmap and says which rows are new.
template <class Pack> void useAtlas(TextRun &out, Pack &pack) {
    out.atlasPixels = pack.bitmap.data();
    out.atlasWidth = pack.atlasW;
    out.atlasHeight = pack.atlasH;
    if (pack.rebuilt) {
        pack.version += 2;   // not consecutive: the whole atlas is uploaded
        pack.rebuilt = false;
    } else if (pack.dirtyY1 > pack.dirtyY0) {
        pack.version += 1;
    }
    out.atlasVersion = pack.version;
    out.dirtyY0 = pack.dirtyY0;
    out.dirtyY1 = pack.dirtyY1;
    pack.dirtyY0 = pack.dirtyY1 = 0;
}

struct ResolvedFont {
    FontAtlas *atlas = nullptr;
    float size = 28.f;
    float emScale = 0.f;
};

ResolvedFont resolveFont(const std::string &fontStr) {
    static std::string s_lastFontStr;
    static uint32_t s_lastGen = ~0u;
    static ResolvedFont s_lastResolved;
    if (s_lastGen == g_fontCacheGen && fontStr == s_lastFontStr)
        return s_lastResolved;

    std::string rest = fontStr;
    size_t pxPos = rest.find("px ");
    float size = 28.f;
    if (pxPos != std::string::npos) {
        size_t numStart = pxPos;
        while (numStart > 0) {
            const char ch = rest[numStart - 1];
            if ((ch >= '0' && ch <= '9') || ch == '.') numStart--;
            else break;
        }
        const float parsed = (float)atof(rest.substr(numStart, pxPos - numStart).c_str());
        if (parsed > 0.f) size = parsed;
        rest = rest.substr(pxPos + 3);
    }

    auto trimToken = [](const std::string &s) -> std::string {
        size_t a = 0, b = s.size();
        while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\'' || s[a] == '"')) a++;
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\'' || s[b - 1] == '"')) b--;
        return s.substr(a, b - a);
    };
    auto findAtlas = [](const std::string &name) -> FontAtlas * {
        if (name.empty()) return nullptr;
        auto it = g_fonts.find(name);
        if (it != g_fonts.end() && !it->second.ttf.empty()) return &it->second;
        for (auto &kv : g_fonts) {
            if (kv.second.ttf.empty() || kv.first.size() != name.size()) continue;
            bool eq = true;
            for (size_t i = 0; i < name.size(); ++i) {
                char a = kv.first[i], b = name[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
                if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
                if (a != b) { eq = false; break; }
            }
            if (eq) return &kv.second;
        }
        auto lower = [](std::string s) {
            for (char &c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
            return s;
        };
        auto declared = g_declaredFonts.find(lower(name));
        if (declared != g_declaredFonts.end()) {
            const std::string path = declared->second;
            g_declaredFonts.erase(declared);
            loadFont(name, path);
            it = g_fonts.find(name);
            if (it != g_fonts.end()) return &it->second;
        }
        return nullptr;
    };

    FontAtlas *atlas = nullptr;
    size_t pos = 0;
    while (pos <= rest.size() && !atlas) {
        size_t comma = rest.find(',', pos);
        std::string tok = trimToken(comma == std::string::npos ? rest.substr(pos)
                                                               : rest.substr(pos, comma - pos));
        atlas = findAtlas(tok);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    if (!atlas) atlas = findAtlas("GameFont");
    if (!atlas) atlas = findAtlas("rmmz-mainfont");
    if (!atlas) {
        for (auto &kv : g_fonts) {
            if (!kv.second.ttf.empty()) { atlas = &kv.second; break; }
        }
    }

    ResolvedFont out;
    out.size = size;
    if (atlas) {
        out.atlas = atlas;
        out.emScale = stbtt_ScaleForMappingEmToPixels(&atlas->font, size);
    }
    s_lastFontStr = fontStr;
    s_lastGen = g_fontCacheGen;
    s_lastResolved = out;
    return out;
}

#ifdef __ARM_NEON
static inline uint8x8_t neonMul255_8(uint8x8_t a, uint8x8_t b) {
    const uint16x8_t t = vaddq_u16(vmull_u8(a, b), vdupq_n_u16(128));
    return vmovn_u16(vshrq_n_u16(vaddq_u16(t, vshrq_n_u16(t, 8)), 8));
}

static inline void neonBlendOver8(uint8x8x4_t &dst, uint8x8_t cov,
                                  uint8x8_t vr, uint8x8_t vg, uint8x8_t vb,
                                  uint8x8_t vaBase, bool baseOpaque) {
    const uint8x8_t sa = baseOpaque ? cov : neonMul255_8(vaBase, cov);
    const uint8x8_t inv = vsub_u8(vdup_n_u8(255), sa);
    dst.val[0] = vqadd_u8(neonMul255_8(vr, sa), neonMul255_8(dst.val[0], inv));
    dst.val[1] = vqadd_u8(neonMul255_8(vg, sa), neonMul255_8(dst.val[1], inv));
    dst.val[2] = vqadd_u8(neonMul255_8(vb, sa), neonMul255_8(dst.val[2], inv));
    dst.val[3] = vqadd_u8(sa, neonMul255_8(dst.val[3], inv));
}
#endif

static inline uint32_t textMul255u(uint32_t a, uint32_t b) {
    const uint32_t t = a * b + 128u;
    return (t + (t >> 8)) >> 8;
}

static inline void scalarBlendOver1(RGBA &dst, uint32_t cov,
                                    uint32_t sr, uint32_t sg, uint32_t sb,
                                    uint32_t saBase) {
    const uint32_t sa = saBase == 255u ? cov : textMul255u(saBase, cov);
    if (!sa) return;
    if (sa == 255u) {
        dst.r = (uint8_t)sr;
        dst.g = (uint8_t)sg;
        dst.b = (uint8_t)sb;
        dst.a = 255u;
    } else {
        const uint32_t inv = 255u - sa;
        const uint32_t r = textMul255u(sr, sa) + textMul255u(dst.r, inv);
        const uint32_t g = textMul255u(sg, sa) + textMul255u(dst.g, inv);
        const uint32_t b = textMul255u(sb, sa) + textMul255u(dst.b, inv);
        const uint32_t a = sa + textMul255u(dst.a, inv);
        dst.r = (uint8_t)(r > 255u ? 255u : r);
        dst.g = (uint8_t)(g > 255u ? 255u : g);
        dst.b = (uint8_t)(b > 255u ? 255u : b);
        dst.a = (uint8_t)(a > 255u ? 255u : a);
    }
}

void drawTextImpl(dom::Canvas *c, const std::string &text, float x, float y,
                  float maxWidth, bool stroke, const RGBA *color) {
    settleRepaint();
    if (effects::active(c->state)) {
        if (effects::text(c, text, x, y, maxWidth, stroke)) return;
    }
    g_stats.textCalls++;
    c->version++;

    // A canvas stored at render scale (e.g. 0.756 to fit a 960x720 game on
    // the 544-line screen) gets glyphs rasterized at that smaller size, so the
    // text is drawn directly at screen resolution instead of minifying the
    // full-size atlas (which dropped thin strokes). Layout is unchanged.
    float rasterScale = g_backend ? g_backend->textRasterScale(c) : 1.f;
    if (!(rasterScale > 0.f) || rasterScale > 0.99f) rasterScale = 1.f;

    TextRun run;
    if (!buildTextRun(c, text, x, y, maxWidth, stroke, run, rasterScale))
        return;
    if (color) run.color = *color;

    if (g_backend && g_backend->drawText(c, run)) {
        g_stats.gpuText++;
        storeBlank(c, false);
        c->dirty = true;
        return;
    }
    if (rasterScale != 1.f) {
        if (!buildTextRun(c, text, x, y, maxWidth, stroke, run, 1.f))
            return;
        if (color) run.color = *color;
    }

    if (!syncToCpu(c)) return;
    const CanvasStyle &s = c->state;
    const bool fastOver = (s.gco == dom::Gco::SOURCE_OVER);
    const int cw = c->width, ch = c->height;
    const int aw = run.atlasWidth, ah = run.atlasHeight;
    const uint8_t *atlas = run.atlasPixels;
    const RGBA baseCol = run.color;
    const int clipX0 = s.clipping ? std::max(0, (int)std::ceil(s.clipX)) : 0;
    const int clipY0 = s.clipping ? std::max(0, (int)std::ceil(s.clipY)) : 0;
    const int clipX1 = s.clipping ? std::min(cw, (int)std::ceil(s.clipX + s.clipW)) : cw;
    const int clipY1 = s.clipping ? std::min(ch, (int)std::ceil(s.clipY + s.clipH)) : ch;
    const bool fastSpan = fastOver;

    const uint32_t sr1 = baseCol.r, sg1 = baseCol.g, sb1 = baseCol.b, saBase1 = baseCol.a;
#ifdef __ARM_NEON
    const uint8x8_t vr1 = vdup_n_u8(baseCol.r);
    const uint8x8_t vg1 = vdup_n_u8(baseCol.g);
    const uint8x8_t vb1 = vdup_n_u8(baseCol.b);
    const uint8x8_t va1 = vdup_n_u8(baseCol.a);
    const bool opaque1 = (baseCol.a == 255u);
#endif

    for (const TextGlyph &glyph : run.glyphs) {
        // The pixels whose centre is inside the quad, each sampled at that
        // centre. Cutting the corners to whole pixels moved every glyph by a
        // different part of a pixel (small dots fell between two rows).
        const float qw = glyph.x1 - glyph.x0, qh = glyph.y1 - glyph.y0;
        if (!(qw > 0.f) || !(qh > 0.f)) continue;
        const int x0 = (int)std::ceil(glyph.x0 - 0.5f), y0 = (int)std::ceil(glyph.y0 - 0.5f);
        const int x1 = (int)std::ceil(glyph.x1 - 0.5f), y1 = (int)std::ceil(glyph.y1 - 0.5f);
        const int gw = x1 - x0, gh = y1 - y0;
        if (gw <= 0 || gh <= 0) continue;

        if (fastSpan) {
            const int rx0 = std::max(x0, clipX0);
            const int ry0 = std::max(y0, clipY0);
            const int rx1 = std::min(x1, clipX1);
            const int ry1 = std::min(y1, clipY1);
            if (rx0 >= rx1 || ry0 >= ry1) continue;

            // Fixed-point 16.16 atlas coordinates: eliminates per-pixel float
            // divides and software integer divides on ARMv7.
            const float uStepF = (glyph.u1 - glyph.u0) * aw / qw;
            const float vStepF = (glyph.v1 - glyph.v0) * ah / qh;
            const int32_t uStep = (int32_t)(uStepF * 65536.0f);
            const int32_t vStep = (int32_t)(vStepF * 65536.0f);
            const int32_t uBase = (int32_t)((glyph.u0 * aw + (rx0 + 0.5f - glyph.x0) * uStepF) * 65536.0f);
            int32_t vCur = (int32_t)((glyph.v0 * ah + (ry0 + 0.5f - glyph.y0) * vStepF) * 65536.0f);

            const int spanW = rx1 - rx0;
            const int spanH = ry1 - ry0;
            const int au0 = uBase >> 16;
            const int av0 = vCur >> 16;
            const bool is1to1 = std::fabs(uStepF - 1.0f) < 1e-3f &&
                                std::fabs(vStepF - 1.0f) < 1e-3f &&
                                au0 >= 0 && au0 + spanW <= aw &&
                                av0 >= 0 && av0 + spanH <= ah;

            RGBA *rowPtr = c->pixels.data() + (size_t)ry0 * cw;
            if (is1to1) {
                const uint8_t *aRow = atlas + (size_t)av0 * aw + au0;
                for (int r = 0; r < spanH; ++r, rowPtr += cw, aRow += aw) {
                    RGBA *dstRow = rowPtr + rx0;
                    int i = 0;
#ifdef __ARM_NEON
                    for (; i + 8 <= spanW; i += 8) {
                        uint64_t cov8;
                        std::memcpy(&cov8, aRow + i, 8);
                        if (!cov8) continue;
                        const uint8x8_t vcov = vld1_u8(aRow + i);
                        uint8x8x4_t dst = vld4_u8(reinterpret_cast<const uint8_t *>(dstRow + i));
                        neonBlendOver8(dst, vcov, vr1, vg1, vb1, va1, opaque1);
                        vst4_u8(reinterpret_cast<uint8_t *>(dstRow + i), dst);
                    }
#endif
                    for (; i < spanW; ++i) {
                        const uint32_t cov = aRow[i];
                        if (!cov) continue;
                        RGBA &dst = dstRow[i];
                        scalarBlendOver1(dst, cov, sr1, sg1, sb1, saBase1);
                    }
                }
                continue;
            }

            const int awMax = aw - 1, ahMax = ah - 1;
            for (int dyy = ry0; dyy < ry1; ++dyy, rowPtr += cw, vCur += vStep) {
                int av = vCur >> 16;
                if (av < 0) av = 0; else if (av > ahMax) av = ahMax;
                const uint8_t *aRow = atlas + (size_t)av * aw;
                int32_t uCur = uBase;
                for (int dxx = rx0; dxx < rx1; ++dxx, uCur += uStep) {
                    int au = uCur >> 16;
                    if (au < 0) au = 0; else if (au > awMax) au = awMax;
                    const uint32_t cov = aRow[au];
                    if (!cov) continue;
                    RGBA &dst = rowPtr[dxx];
                    scalarBlendOver1(dst, cov, sr1, sg1, sb1, saBase1);
                }
            }
            continue;
        }

        for (int j = 0; j < gh; ++j) {
            const int dyy = y0 + j;
            if (dyy < 0 || dyy >= ch) continue;
            for (int i = 0; i < gw; ++i) {
                const int dxx = x0 + i;
                if (dxx < 0 || dxx >= cw || !insideClip(c, dxx, dyy))
                    continue;

                const float u = glyph.u0 + (glyph.u1 - glyph.u0) * (dxx + 0.5f - glyph.x0) / qw;
                const float v = glyph.v0 + (glyph.v1 - glyph.v0) * (dyy + 0.5f - glyph.y0) / qh;
                int au = (int)(u * aw);
                int av = (int)(v * ah);
                au = std::max(0, std::min(aw - 1, au));
                av = std::max(0, std::min(ah - 1, av));
                const uint8_t coverage = atlas[av * aw + au];
                if (!coverage) continue;

                RGBA col = baseCol;
                col.a = (uint8_t)textMul255u(col.a, coverage);
                blendPixel(px(c, dxx, dyy), col, cpuGco(c));
            }
        }
    }
    cpuModified(c);
}

void drawTextCommon(dom::Canvas *c, const std::string &text, float x, float y,
                    float maxWidth, bool stroke) {
    drawTextImpl(c, text, x, y, maxWidth, stroke, nullptr);
}
} // namespace

void fillText(dom::Canvas *c, const std::string &text, float x, float y, float maxWidth) {
    drawTextCommon(c, text, x, y, maxWidth, false);
}
void strokeText(dom::Canvas *c, const std::string &text, float x, float y, float maxWidth) {
    drawTextCommon(c, text, x, y, maxWidth, true);
}
void drawTextFused(dom::Canvas *c, const std::string &text, float x, float y,
                   float maxWidth, dom::RGBA strokeCol, dom::RGBA fillCol) {
    // Stock MV strokes at full opacity and only fills with the context's.
    const float alpha = c->state.globalAlpha;
    c->state.globalAlpha = 1.f;
    drawTextImpl(c, text, x, y, maxWidth, true, &strokeCol);
    c->state.globalAlpha = alpha;
    drawTextImpl(c, text, x, y, maxWidth, false, &fillCol);
}

float measureText(dom::Canvas *c, const std::string &text) {
    const ResolvedFont rf = resolveFont(c->state.font);
    if (!rf.atlas) return text.size() * rf.size * 0.6f;
    // Keep measureText() on the same CSS-em metric as the packed glyphs.
    int totalAdv = 0;
    float extraEm = 0.f;
    for (size_t i = 0; i < text.size();) {
        const uint32_t cp = nextCodepoint(text, i);
        if (rf.atlas->ownAscii(cp)) { totalAdv += rf.atlas->hAdvance[cp - 32]; continue; }
        if (cp < 32) continue;
        const float em = advanceEm(*rf.atlas, cp);
        if (em == em) extraEm += em;
    }
    return totalAdv * rf.emScale + extraEm * rf.size;
}

// Larger scaled letters are stretched from this size instead of packed anew.
static constexpr float kMaxScaledGlyphPx = 128.f;

bool buildTextRun(dom::Canvas *c, const std::string &text, float x, float y,
                  float maxWidth, bool stroke, TextRun &out, float rasterScale) {
    const CanvasStyle &s = c->state;
    const ResolvedFont rf = resolveFont(s.font);
    if (!rf.atlas) return false;
    const float size = rf.size;

    // Quantize so nearby scales share one atlas.
    const float rs = rasterScale < 0.99f
        ? std::max(0.25f, std::round(rasterScale * 64.f) / 64.f) : 1.f;
    // scale() makes the letters larger or smaller too (PIXI.Text draws that way
    // for a resolution other than 1). They are packed near the size they are
    // drawn at, in steps so an animated scale does not need a pack per frame.
    // Turned or mirrored text still keeps upright letters of the plain size.
    float kx = 1.f, ky = 1.f, kr = 1.f;
    if (s.hasTransform && s.m01 == 0.f && s.m10 == 0.f && s.m00 > 0.f && s.m11 > 0.f) {
        kx = s.m00;
        ky = s.m11;
        kr = std::max(0.25f, std::ceil(ky * 4.f - 0.01f) / 4.f);
        if (size * rs * kr > kMaxScaledGlyphPx)
            kr = std::max(std::min(1.f, ky), kMaxScaledGlyphPx / (size * rs));
    }
    const float em = size * rs * kr;   // letter size in the pack
    GlyphPack *pack = getPackForAtlas(*rf.atlas, s.font.c_str(), em);
    if (!pack) return false;
    OutlinePack *outline = nullptr;
    if (stroke) {
        const int width = std::max(1, (int)std::lround(s.lineWidth * rs * kr * 8.f));
        outline = &pack->outlines[width];
        outline->radius = width / 16.f * pack->over;
        // Whole pixels, so that the outline and the letter round alike.
        outline->pad = ((int)std::ceil(outline->radius) / pack->over + 1) * pack->over;
    }

    float penX = x;
    float baseline = y;
    // Text wider than maxWidth is squeezed to it, as browsers do.
    float width = 0.f, squeeze = 1.f;
    if (maxWidth > 0.f || s.textAlign == "center" || s.textAlign == "right")
        width = measureText(c, text);
    if (maxWidth > 0.f && width > maxWidth + 0.01f) {
        squeeze = maxWidth / width;
        width = maxWidth;
    }
    if (s.textAlign == "center") penX -= width / 2;
    else if (s.textAlign == "right") penX -= width;

    if (s.hasTransform) {
        const float tx = s.m00 * penX + s.m10 * baseline + s.m02;
        const float ty = s.m01 * penX + s.m11 * baseline + s.m12;
        penX = tx;
        baseline = ty;
    }

    out = {};
    out.color = stroke
        ? RGBA{s.strokeR, s.strokeG, s.strokeB,
               (uint8_t)(s.strokeA * s.globalAlpha)}
        : RGBA{s.fillR, s.fillG, s.fillB,
               (uint8_t)(s.fillA * s.globalAlpha)};
    out.glyphs.reserve(text.size());

    // Walk the pen in raster (target) pixels, emit quads in canvas pixels.
    // gx, gy: how much larger a packed letter is drawn than it was packed.
    const float inv = 1.f / rs;
    const float gx = squeeze * (kx / kr), gy = ky / kr;
    // Browsers put the baseline of upright text on a whole pixel row. Between
    // two rows the flat strokes are spread over both, and a pixel-font plugin
    // that clears every faint pixel then removes them (#103).
    float rx = penX * rs, ry = std::floor(baseline * rs + 0.5f);
    const float rowY = ry * inv;
    // Pack any new characters first. A full atlas restarts and drops glyphs
    // packed before it, so a second pass puts back this text's ones.
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < text.size();) {
            const uint32_t cp = nextCodepoint(text, i);
            const stbtt_packedchar *g = rf.atlas->ownAscii(cp) ? asciiGlyph(*rf.atlas, *pack, cp)
                                      : cp > ' ' ? packedGlyph(*rf.atlas, *pack, cp) : nullptr;
            if (outline && g) outlinedGlyph(*pack, *outline, cp, *g);
        }
    }
    for (size_t i = 0; i < text.size();) {
        const uint32_t cp = nextCodepoint(text, i);
        stbtt_aligned_quad q;
        if (rf.atlas->ownAscii(cp)) {
            stbtt_GetPackedQuad(pack->chars, pack->atlasW, pack->atlasH,
                                (int)cp - 32, &rx, &ry, &q, 0);
        } else if (cp >= 32) {
            auto it = pack->extra.find(cp);
            if (it == pack->extra.end()) {
                // A space the font lacks, or a character no font has: move on
                // by what the measurement counts.
                const float adv = advanceEm(*rf.atlas, cp);
                if (adv == adv) rx += adv * em;
                continue;
            }
            stbtt_GetPackedQuad(&it->second, pack->atlasW, pack->atlasH, 0, &rx, &ry, &q, 0);
        } else {
            continue;
        }
        if (q.x1 <= q.x0 || q.y1 <= q.y0) continue;
        if (outline) {
            auto it = outline->cells.find(cp);
            if (it == outline->cells.end()) continue;
            const OutlinePack::Cell &o = it->second;
            const float border = (float)outline->pad / pack->over;
            q.x0 -= border; q.y0 -= border; q.x1 += border; q.y1 += border;
            q.s0 = (float)o.x / outline->atlasW; q.s1 = (float)(o.x + o.w) / outline->atlasW;
            q.t0 = (float)o.y / outline->atlasH; q.t1 = (float)(o.y + o.h) / outline->atlasH;
        }
        out.glyphs.push_back({
            penX + (q.x0 * inv - penX) * gx, gy == 1.f ? q.y0 * inv : rowY + (q.y0 * inv - rowY) * gy,
            penX + (q.x1 * inv - penX) * gx, gy == 1.f ? q.y1 * inv : rowY + (q.y1 * inv - rowY) * gy,
            q.s0, q.t0, q.s1, q.t1
        });
    }
    if (outline) useAtlas(out, *outline);
    else useAtlas(out, *pack);
    return true;
}

// ---- paths ----------------------------------------------------------------------
// The path is a list of sub-paths over the flat pathX/pathY point arrays.
// Curves are flattened to line points when they are added. Points stay in
// user space; fill/stroke/clip apply the transform current at that time.

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTau = 2.f * kPi;

struct Pt { float x, y; };

// Paths built before sub-paths existed (or by tests) have points but no list.
void normalizePath(dom::CanvasStyle &s) {
    const size_t n = std::min(s.pathX.size(), s.pathY.size());
    s.pathX.resize(n);
    s.pathY.resize(n);
    if (s.subStart.empty() && n) {
        s.subStart.push_back(0);
        s.subClosed.push_back(s.pathClosed ? 1 : 0);
    }
}

void pushPoint(dom::CanvasStyle &s, float x, float y) {
    s.pathX.push_back(x);
    s.pathY.push_back(y);
}

void newSubpath(dom::CanvasStyle &s, float x, float y) {
    s.subStart.push_back((uint32_t)s.pathX.size());
    s.subClosed.push_back(0);
    pushPoint(s, x, y);
}

// The point the next segment starts from; false when the path is empty.
bool currentPoint(const dom::CanvasStyle &s, float &x, float &y) {
    if (s.subStart.empty()) return false;
    const size_t i = s.subClosed.back() ? s.subStart.back() : s.pathX.size() - 1;
    x = s.pathX[i];
    y = s.pathY[i];
    return true;
}

// lineTo semantics: a straight line from the current point to (x, y). After
// closePath the next segment starts a new sub-path at the closed one's start.
void lineToPoint(dom::CanvasStyle &s, float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y)) return;
    if (s.subStart.empty()) {
        newSubpath(s, x, y);
        return;
    }
    if (s.subClosed.back()) {
        const size_t i = s.subStart.back();
        newSubpath(s, s.pathX[i], s.pathY[i]);
    }
    pushPoint(s, x, y);
}

// The curve/arc commands start from (x, y) when the path is empty.
void ensureSubpath(dom::CanvasStyle &s, float x, float y) {
    if (s.subStart.empty()) newSubpath(s, x, y);
}

// Line segments for an arc of radius r over |sweep| radians: about 0.35 px
// of error, at most 128 for a full turn.
int arcSegments(float r, float sweep) {
    sweep = std::fabs(sweep);
    if (sweep <= 0.f) return 0;
    float step = kTau / 16.f;
    if (r > 0.35f) step = std::min(step, 2.f * std::acos(1.f - 0.35f / r));
    step = std::max(step, kTau / 128.f);
    return std::max(1, (int)std::ceil(sweep / step - 1e-4f));
}

// The signed sweep from a0 to a1, as the canvas arc() rules define it.
float arcSweep(float a0, float a1, bool anticlockwise) {
    if (!anticlockwise) {
        float d = a1 - a0;
        if (d >= kTau) return kTau;
        d = std::fmod(d, kTau);
        if (d < 0) d += kTau;
        return d;
    }
    float d = a0 - a1;
    if (d >= kTau) return -kTau;
    d = std::fmod(d, kTau);
    if (d < 0) d += kTau;
    return -d;
}

void addEllipse(dom::CanvasStyle &s, float cx, float cy, float rx, float ry,
                float rotation, float a0, float a1, bool anticlockwise) {
    if (!(rx >= 0.f) || !(ry >= 0.f) || !std::isfinite(cx) || !std::isfinite(cy) ||
        !std::isfinite(a0) || !std::isfinite(a1) || !std::isfinite(rotation))
        return;
    const float sweep = arcSweep(a0, a1, anticlockwise);
    const float cr = std::cos(rotation), sr = std::sin(rotation);
    auto point = [&](float t, float &x, float &y) {
        const float ex = rx * std::cos(t), ey = ry * std::sin(t);
        x = cx + ex * cr - ey * sr;
        y = cy + ex * sr + ey * cr;
    };
    float x, y;
    point(a0, x, y);
    lineToPoint(s, x, y);
    const int n = arcSegments(std::max(rx, ry), sweep);
    for (int i = 1; i <= n; ++i) {
        point(a0 + sweep * (float)i / (float)n, x, y);
        pushPoint(s, x, y);
    }
}

// Segments for a curve whose control polygon is len pixels long.
int curveSegments(float len) {
    return std::max(2, std::min(64, (int)std::ceil(std::sqrt(std::max(0.f, len)) * 1.5f)));
}

void transformPt(const dom::CanvasStyle &s, float x, float y, float &ox, float &oy) {
    if (!s.hasTransform) {
        ox = x;
        oy = y;
        return;
    }
    ox = s.m00 * x + s.m10 * y + s.m02;
    oy = s.m01 * x + s.m11 * y + s.m12;
}

void updateHasTransform(dom::CanvasStyle &s) {
    s.hasTransform = s.m00 != 1 || s.m01 != 0 || s.m10 != 0 ||
                     s.m11 != 1 || s.m02 != 0 || s.m12 != 0;
}

// One device-space polygon per sub-path (closing edge implied).
void devicePolygons(const dom::CanvasStyle &s, std::vector<std::vector<Pt>> &out) {
    out.clear();
    for (size_t i = 0, n = subpathCount(s); i < n; ++i) {
        size_t b, e;
        bool closed;
        subpathRange(s, i, b, e, closed);
        if (e - b < 2) continue;
        std::vector<Pt> poly;
        poly.reserve(e - b);
        for (size_t k = b; k < e; ++k) {
            Pt p;
            transformPt(s, s.pathX[k], s.pathY[k], p.x, p.y);
            poly.push_back(p);
        }
        out.push_back(std::move(poly));
    }
}

// Winding number (nonzero) or crossing parity (even-odd) at (x, y).
bool insidePolygons(const std::vector<std::vector<Pt>> &polys, float x, float y,
                    bool evenOdd) {
    int winding = 0;
    for (const auto &poly : polys) {
        const size_t n = poly.size();
        for (size_t k = 0; k < n; ++k) {
            const Pt &a = poly[k], &b = poly[(k + 1) % n];
            if ((a.y <= y) == (b.y <= y)) continue;
            const float xi = a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x);
            if (x < xi) winding += (b.y > a.y) ? 1 : -1;
        }
    }
    return evenOdd ? (winding & 1) != 0 : winding != 0;
}

inline bool insideTriangle(float px, float py, const float *t) {
    const float d1 = (px - t[2]) * (t[1] - t[3]) - (t[0] - t[2]) * (py - t[3]);
    const float d2 = (px - t[4]) * (t[3] - t[5]) - (t[2] - t[4]) * (py - t[5]);
    const float d3 = (px - t[0]) * (t[5] - t[1]) - (t[4] - t[0]) * (py - t[1]);
    const bool neg = d1 < 0 || d2 < 0 || d3 < 0;
    const bool pos = d1 > 0 || d2 > 0 || d3 > 0;
    return !(neg && pos);
}

void addTri(std::vector<float> &out, Pt a, Pt b, Pt c) {
    out.insert(out.end(), {a.x, a.y, b.x, b.y, c.x, c.y});
}

// A fan around p from direction angle t0 over sweep radians, radius r.
void addFan(std::vector<float> &out, Pt p, float r, float t0, float sweep) {
    const int n = std::max(1, arcSegments(r, sweep));
    Pt prev{p.x + r * std::cos(t0), p.y + r * std::sin(t0)};
    for (int i = 1; i <= n; ++i) {
        const float t = t0 + sweep * (float)i / (float)n;
        Pt cur{p.x + r * std::cos(t), p.y + r * std::sin(t)};
        addTri(out, p, prev, cur);
        prev = cur;
    }
}

enum class Join { Miter, Round, Bevel };
enum class Cap { Butt, Round, Square };

void strokePolyline(std::vector<Pt> pts, bool closed, float hw, Join join, Cap cap,
                    float miterLimit, std::vector<float> &out) {
    // Drop repeated points: zero-length segments have no direction.
    std::vector<Pt> p;
    p.reserve(pts.size());
    for (const Pt &q : pts) {
        if (!p.empty() && std::fabs(p.back().x - q.x) < 1e-4f &&
            std::fabs(p.back().y - q.y) < 1e-4f)
            continue;
        p.push_back(q);
    }
    if (closed && p.size() > 1 && std::fabs(p.front().x - p.back().x) < 1e-4f &&
        std::fabs(p.front().y - p.back().y) < 1e-4f)
        p.pop_back();
    const size_t n = p.size();
    if (n == 0) return;
    if (n == 1) {
        // A zero-length sub-path still shows its cap.
        if (closed || cap == Cap::Butt) return;
        if (cap == Cap::Round) {
            addFan(out, p[0], hw, 0.f, kTau);
        } else {
            const Pt a{p[0].x - hw, p[0].y - hw}, b{p[0].x + hw, p[0].y - hw};
            const Pt c{p[0].x + hw, p[0].y + hw}, d{p[0].x - hw, p[0].y + hw};
            addTri(out, a, b, c);
            addTri(out, a, c, d);
        }
        return;
    }
    if (closed && n == 2) closed = false;  // a closed 2-point path is one line drawn twice
    const size_t segs = closed ? n : n - 1;
    std::vector<Pt> dir(segs);
    for (size_t i = 0; i < segs; ++i) {
        const Pt &a = p[i], &b = p[(i + 1) % n];
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        dir[i] = {dx / len, dy / len};
    }
    for (size_t i = 0; i < segs; ++i) {
        Pt a = p[i], b = p[(i + 1) % n];
        const Pt d = dir[i];
        if (!closed && cap == Cap::Square) {
            if (i == 0) a = {a.x - d.x * hw, a.y - d.y * hw};
            if (i == segs - 1) b = {b.x + d.x * hw, b.y + d.y * hw};
        }
        const Pt nn{-d.y * hw, d.x * hw};
        const Pt a0{a.x + nn.x, a.y + nn.y}, a1{a.x - nn.x, a.y - nn.y};
        const Pt b0{b.x + nn.x, b.y + nn.y}, b1{b.x - nn.x, b.y - nn.y};
        addTri(out, a0, b0, a1);
        addTri(out, b0, b1, a1);
    }
    // Joins where two segments meet.
    const size_t firstJoin = closed ? 0 : 1, lastJoin = closed ? n : n - 1;
    for (size_t k = firstJoin; k < lastJoin; ++k) {
        const Pt d0 = dir[(k + segs - 1) % segs], d1 = dir[k % segs];
        const float cross = d0.x * d1.y - d0.y * d1.x;
        const float dot = d0.x * d1.x + d0.y * d1.y;
        if (std::fabs(cross) < 1e-6f && dot > 0) continue;  // straight on
        const float side = cross > 0 ? -1.f : 1.f;           // the outer side
        const Pt o0{-d0.y * hw * side, d0.x * hw * side};
        const Pt o1{-d1.y * hw * side, d1.x * hw * side};
        const Pt c = p[k];
        if (join == Join::Round) {
            const float t0 = std::atan2(o0.y, o0.x);
            float sweep = std::atan2(o1.y, o1.x) - t0;
            while (sweep > kPi) sweep -= kTau;
            while (sweep < -kPi) sweep += kTau;
            addFan(out, c, hw, t0, sweep);
            continue;
        }
        const Pt e0{c.x + o0.x, c.y + o0.y}, e1{c.x + o1.x, c.y + o1.y};
        const float cosHalf = std::sqrt(std::max(0.f, (1.f + dot) * 0.5f));
        const float ratio = cosHalf > 1e-6f ? 1.f / cosHalf : 1e9f;
        if (join == Join::Miter && ratio <= miterLimit) {
            float mx = o0.x + o1.x, my = o0.y + o1.y;
            const float ml = std::sqrt(mx * mx + my * my);
            if (ml > 1e-6f) {
                mx = mx / ml * hw * ratio;
                my = my / ml * hw * ratio;
                const Pt m{c.x + mx, c.y + my};
                addTri(out, c, e0, m);
                addTri(out, c, m, e1);
                continue;
            }
        }
        addTri(out, c, e0, e1);
    }
    if (!closed && cap == Cap::Round) {
        const Pt d0 = dir.front(), d1 = dir.back();
        addFan(out, p.front(), hw, std::atan2(d0.x, -d0.y), kPi);
        addFan(out, p.back(), hw, std::atan2(-d1.x, d1.y), kPi);
    }
}

// Splits one polyline into the dash pieces of pattern (lengths in pixels).
void dashPolyline(const std::vector<Pt> &pts, bool closed, const std::vector<float> &pattern,
                  float offset, std::vector<std::vector<Pt>> &pieces) {
    float total = 0;
    for (float v : pattern) total += v;
    if (total <= 0) return;
    size_t idx = 0;
    float left = pattern[0];
    offset = std::fmod(offset, total);
    if (offset < 0) offset += total;
    while (offset > 0) {
        if (offset >= left) {
            offset -= left;
            idx = (idx + 1) % pattern.size();
            left = pattern[idx];
        } else {
            left -= offset;
            offset = 0;
        }
    }
    std::vector<Pt> cur;
    if (idx % 2 == 0) cur.push_back(pts[0]);
    const size_t n = pts.size(), segs = closed ? n : n - 1;
    for (size_t i = 0; i < segs; ++i) {
        Pt a = pts[i];
        const Pt b = pts[(i + 1) % n];
        float segLen = std::hypot(b.x - a.x, b.y - a.y);
        while (segLen > 0) {
            const float step = std::min(segLen, left);
            const float t = step / segLen;
            const Pt m{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
            if (idx % 2 == 0) cur.push_back(m);
            segLen -= step;
            left -= step;
            a = m;
            if (left <= 1e-5f) {
                if (idx % 2 == 0 && cur.size() > 1) pieces.push_back(cur);
                cur.clear();
                idx = (idx + 1) % pattern.size();
                left = pattern[idx];
                if (idx % 2 == 0) cur.push_back(a);
            }
        }
    }
    if (idx % 2 == 0 && cur.size() > 1) pieces.push_back(cur);
}

float strokeWidthScale(const dom::CanvasStyle &s) {
    if (!s.hasTransform) return 1.f;
    const float sx = std::sqrt(s.m00 * s.m00 + s.m01 * s.m01);
    const float sy = std::sqrt(s.m10 * s.m10 + s.m11 * s.m11);
    return std::max(0.001f, (sx + sy) * 0.5f);
}

// Pixels whose centres the triangles cover, blended once each.
void rasterizeTriangles(dom::Canvas *c, const std::vector<float> &tris, RGBA color) {
    if (tris.empty()) return;
    float minX = tris[0], maxX = tris[0], minY = tris[1], maxY = tris[1];
    for (size_t i = 0; i + 1 < tris.size(); i += 2) {
        minX = std::min(minX, tris[i]);
        maxX = std::max(maxX, tris[i]);
        minY = std::min(minY, tris[i + 1]);
        maxY = std::max(maxY, tris[i + 1]);
    }
    const int x0 = std::max(0, (int)std::floor(minX)), y0 = std::max(0, (int)std::floor(minY));
    const int x1 = std::min(c->width - 1, (int)std::ceil(maxX));
    const int y1 = std::min(c->height - 1, (int)std::ceil(maxY));
    if (x1 < x0 || y1 < y0) return;
    const int w = x1 - x0 + 1;
    std::vector<uint8_t> mask((size_t)w * (y1 - y0 + 1), 0);
    for (size_t t = 0; t + 5 < tris.size(); t += 6) {
        const float *tri = &tris[t];
        const int tx0 = std::max(x0, (int)std::floor(std::min({tri[0], tri[2], tri[4]})));
        const int tx1 = std::min(x1, (int)std::ceil(std::max({tri[0], tri[2], tri[4]})));
        const int ty0 = std::max(y0, (int)std::floor(std::min({tri[1], tri[3], tri[5]})));
        const int ty1 = std::min(y1, (int)std::ceil(std::max({tri[1], tri[3], tri[5]})));
        for (int y = ty0; y <= ty1; ++y)
            for (int x = tx0; x <= tx1; ++x)
                if (insideTriangle(x + 0.5f, y + 0.5f, tri)) mask[(size_t)(y - y0) * w + (x - x0)] = 1;
    }
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
            if (mask[(size_t)(y - y0) * w + (x - x0)] && insideClip(c, x, y))
                blendPixel(px(c, x, y), color, cpuGco(c));
}
} // namespace

size_t subpathCount(const dom::CanvasStyle &s) {
    if (s.subStart.empty()) return std::min(s.pathX.size(), s.pathY.size()) ? 1 : 0;
    return s.subStart.size();
}

void subpathRange(const dom::CanvasStyle &s, size_t i, size_t &begin, size_t &end,
                  bool &closed) {
    const size_t n = std::min(s.pathX.size(), s.pathY.size());
    if (s.subStart.empty()) {
        begin = 0;
        end = n;
        closed = s.pathClosed;
        return;
    }
    begin = std::min<size_t>(s.subStart[i], n);
    end = i + 1 < s.subStart.size() ? std::min<size_t>(s.subStart[i + 1], n) : n;
    closed = i < s.subClosed.size() && s.subClosed[i];
}

void beginPath(dom::Canvas *c) {
    c->state.pathX.clear();
    c->state.pathY.clear();
    c->state.subStart.clear();
    c->state.subClosed.clear();
    c->state.pathClosed = false;
}

void rectPath(dom::Canvas *c, float x, float y, float w, float h) {
    dom::CanvasStyle &s = c->state;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h)) return;
    normalizePath(s);
    newSubpath(s, x, y);
    pushPoint(s, x + w, y);
    pushPoint(s, x + w, y + h);
    pushPoint(s, x, y + h);
    s.subClosed.back() = 1;
    s.pathClosed = true;
}

void moveToPath(dom::Canvas *c, float x, float y) {
    dom::CanvasStyle &s = c->state;
    if (!std::isfinite(x) || !std::isfinite(y)) return;
    normalizePath(s);
    // moveTo right after moveTo only moves the lone point.
    if (!s.subStart.empty() && !s.subClosed.back() && s.pathX.size() - s.subStart.back() == 1) {
        s.pathX.back() = x;
        s.pathY.back() = y;
        return;
    }
    newSubpath(s, x, y);
}

void lineToPath(dom::Canvas *c, float x, float y) {
    normalizePath(c->state);
    lineToPoint(c->state, x, y);
}

void arcPath(dom::Canvas *c, float x, float y, float radius, float a0, float a1,
             bool anticlockwise) {
    normalizePath(c->state);
    addEllipse(c->state, x, y, radius, radius, 0.f, a0, a1, anticlockwise);
}

void ellipsePath(dom::Canvas *c, float x, float y, float rx, float ry,
                 float rotation, float a0, float a1, bool anticlockwise) {
    normalizePath(c->state);
    addEllipse(c->state, x, y, rx, ry, rotation, a0, a1, anticlockwise);
}

void arcToPath(dom::Canvas *c, float x1, float y1, float x2, float y2, float radius) {
    dom::CanvasStyle &s = c->state;
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) ||
        !std::isfinite(y2) || !(radius >= 0.f))
        return;
    normalizePath(s);
    ensureSubpath(s, x1, y1);
    float x0, y0;
    currentPoint(s, x0, y0);
    const float v1x = x0 - x1, v1y = y0 - y1, v2x = x2 - x1, v2y = y2 - y1;
    const float l1 = std::sqrt(v1x * v1x + v1y * v1y), l2 = std::sqrt(v2x * v2x + v2y * v2y);
    const float cross = v1x * v2y - v1y * v2x;
    if (l1 < 1e-6f || l2 < 1e-6f || radius == 0.f || std::fabs(cross) < 1e-6f * l1 * l2) {
        lineToPoint(s, x1, y1);
        return;
    }
    const float u1x = v1x / l1, u1y = v1y / l1, u2x = v2x / l2, u2y = v2y / l2;
    const float cosT = std::max(-1.f, std::min(1.f, u1x * u2x + u1y * u2y));
    const float theta = std::acos(cosT);  // angle at (x1, y1)
    const float tangent = radius / std::tan(theta * 0.5f);
    float bx = u1x + u2x, by = u1y + u2y;
    const float bl = std::sqrt(bx * bx + by * by);
    bx /= bl;
    by /= bl;
    const float centerDist = radius / std::sin(theta * 0.5f);
    const float cx = x1 + bx * centerDist, cy = y1 + by * centerDist;
    const float t1x = x1 + u1x * tangent, t1y = y1 + u1y * tangent;
    const float t2x = x1 + u2x * tangent, t2y = y1 + u2y * tangent;
    const float a0 = std::atan2(t1y - cy, t1x - cx), a1 = std::atan2(t2y - cy, t2x - cx);
    // The short way round (the arc between the tangent points is under pi).
    const bool anticlockwise = arcSweep(a0, a1, false) > kPi;
    addEllipse(s, cx, cy, radius, radius, 0.f, a0, a1, anticlockwise);
}

void quadraticCurvePath(dom::Canvas *c, float cpx, float cpy, float x, float y) {
    dom::CanvasStyle &s = c->state;
    if (!std::isfinite(cpx) || !std::isfinite(cpy) || !std::isfinite(x) || !std::isfinite(y)) return;
    normalizePath(s);
    ensureSubpath(s, cpx, cpy);
    float x0, y0;
    currentPoint(s, x0, y0);
    const int n = curveSegments(std::hypot(cpx - x0, cpy - y0) + std::hypot(x - cpx, y - cpy));
    for (int i = 1; i <= n; ++i) {
        const float t = (float)i / n, u = 1 - t;
        lineToPoint(s, u * u * x0 + 2 * u * t * cpx + t * t * x,
                    u * u * y0 + 2 * u * t * cpy + t * t * y);
    }
}

void bezierCurvePath(dom::Canvas *c, float cp1x, float cp1y, float cp2x, float cp2y,
                     float x, float y) {
    dom::CanvasStyle &s = c->state;
    if (!std::isfinite(cp1x) || !std::isfinite(cp1y) || !std::isfinite(cp2x) ||
        !std::isfinite(cp2y) || !std::isfinite(x) || !std::isfinite(y))
        return;
    normalizePath(s);
    ensureSubpath(s, cp1x, cp1y);
    float x0, y0;
    currentPoint(s, x0, y0);
    const int n = curveSegments(std::hypot(cp1x - x0, cp1y - y0) +
                                std::hypot(cp2x - cp1x, cp2y - cp1y) +
                                std::hypot(x - cp2x, y - cp2y));
    for (int i = 1; i <= n; ++i) {
        const float t = (float)i / n, u = 1 - t;
        const float a = u * u * u, b = 3 * u * u * t, cc = 3 * u * t * t, d = t * t * t;
        lineToPoint(s, a * x0 + b * cp1x + cc * cp2x + d * x,
                    a * y0 + b * cp1y + cc * cp2y + d * y);
    }
}

void roundRectPath(dom::Canvas *c, float x, float y, float w, float h, const float radii[8]) {
    dom::CanvasStyle &s = c->state;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h)) return;
    normalizePath(s);
    // ul, ur, lr, ll corners as (rx, ry); negative sizes mirror the corners.
    float r[4][2];
    for (int i = 0; i < 4; ++i) {
        r[i][0] = std::max(0.f, std::isfinite(radii[i * 2]) ? radii[i * 2] : 0.f);
        r[i][1] = std::max(0.f, std::isfinite(radii[i * 2 + 1]) ? radii[i * 2 + 1] : 0.f);
    }
    if (w < 0) {
        x += w;
        w = -w;
        std::swap(r[0], r[1]);
        std::swap(r[2], r[3]);
    }
    if (h < 0) {
        y += h;
        h = -h;
        std::swap(r[0], r[3]);
        std::swap(r[1], r[2]);
    }
    float scale = 1.f;
    auto fit = [&](float side, float a, float b) {
        if (a + b > side && a + b > 0) scale = std::min(scale, side / (a + b));
    };
    fit(w, r[0][0], r[1][0]);
    fit(w, r[3][0], r[2][0]);
    fit(h, r[0][1], r[3][1]);
    fit(h, r[1][1], r[2][1]);
    for (auto &q : r) {
        q[0] *= scale;
        q[1] *= scale;
    }
    newSubpath(s, x + r[0][0], y);
    pushPoint(s, x + w - r[1][0], y);
    addEllipse(s, x + w - r[1][0], y + r[1][1], r[1][0], r[1][1], 0, -kPi / 2, 0, false);
    lineToPoint(s, x + w, y + h - r[2][1]);
    addEllipse(s, x + w - r[2][0], y + h - r[2][1], r[2][0], r[2][1], 0, 0, kPi / 2, false);
    lineToPoint(s, x + r[3][0], y + h);
    addEllipse(s, x + r[3][0], y + h - r[3][1], r[3][0], r[3][1], 0, kPi / 2, kPi, false);
    lineToPoint(s, x, y + r[0][1]);
    addEllipse(s, x + r[0][0], y + r[0][1], r[0][0], r[0][1], 0, kPi, kPi * 1.5f, false);
    s.subClosed.back() = 1;
    s.pathClosed = true;
}

void closePath(dom::Canvas *c) {
    dom::CanvasStyle &s = c->state;
    normalizePath(s);
    if (!s.subStart.empty()) s.subClosed.back() = 1;
    s.pathClosed = true;
}

void fillPath(dom::Canvas *c, bool evenOdd) {
    settleRepaint();
    g_stats.pathCalls++;
    dom::CanvasStyle &s0 = c->state;
    normalizePath(s0);
    if (s0.pathX.size() < 3) return;
    s0.fillEvenOdd = evenOdd;
    if (effects::active(s0) && effects::fillPath(c, evenOdd)) return;
    c->version++;
    // Pixi 5 fills with a pattern of one colour. The GPU takes the colour.
    RGBA plain;
    const bool onePattern = g_plainPaths && g_backend && plainPattern(s0, plain);
    const RGBA fill = {s0.fillR, s0.fillG, s0.fillB, s0.fillA};
    const bool gradient = s0.hasGradientFill;
    if (onePattern) {
        const RGBA colour = straightPixel(plain);
        s0.hasPatternFill = s0.hasGradientFill = false;
        s0.fillR = colour.r; s0.fillG = colour.g; s0.fillB = colour.b; s0.fillA = colour.a;
    }
    const bool onGpu = g_backend && g_backend->fillPath(c);
    if (onePattern) {
        s0.hasPatternFill = true; s0.hasGradientFill = gradient;
        s0.fillR = fill.r; s0.fillG = fill.g; s0.fillB = fill.b; s0.fillA = fill.a;
    }
    if (onGpu) {
        g_stats.gpuPath++;
        storeBlank(c, false);
        c->dirty = true;
        return;
    }
    if (!syncToCpu(c)) return;
    if (c->state.hasPatternFill && c->state.patternCanvas && !syncToCpu(c->state.patternCanvas))
        return;
    std::vector<std::vector<Pt>> polys;
    devicePolygons(c->state, polys);
    if (polys.empty()) return;
    float minX = polys[0][0].x, maxX = minX, minY = polys[0][0].y, maxY = minY;
    for (const auto &poly : polys)
        for (const Pt &p : poly) {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
    const CanvasStyle &s = c->state;
    const int y0 = std::max(0, (int)std::floor(minY)), y1 = std::min(c->height - 1, (int)std::ceil(maxY));
    const int x0 = std::max(0, (int)std::floor(minX)), x1 = std::min(c->width - 1, (int)std::ceil(maxX));
    if (g_fastPixels && x0 <= x1) {
        // insidePolygons for a whole row at once: where the row meets an edge
        // is the same for all its pixels. Asking for each pixel cost pixels x
        // edges (#130: 285 ms a frame for one shadow).
        RGBA solid = {s.fillR, s.fillG, s.fillB, s.fillA}, one;
        // Pixi's canvas Graphics fill with a pattern of one colour: the pattern
        // was looked up and blended for each of the 160,000 pixels of a shadow
        // (#130: 115 ms a frame).
        const bool onePattern = g_plainPaths && plainPattern(s, one);
        const bool plain = onePattern || (!s.hasPatternFill && !s.hasGradientFill);
        if (onePattern) solid = straightPixel(one);
        solid.a = uint8_t(solid.a * s.globalAlpha);
        const bool covers = plain && solid.a == 255 && s.gco == dom::Gco::SOURCE_OVER && !s.clipping;
        static std::vector<std::pair<float, int>> meets;
        for (int j = y0; j <= y1; j++) {
            const float y = j + 0.5f;
            int winding = 0;
            meets.clear();
            for (const auto &poly : polys) {
                const size_t n = poly.size();
                for (size_t k = 0; k < n; ++k) {
                    const Pt &a = poly[k], &b = poly[k + 1 < n ? k + 1 : 0];
                    if ((a.y <= y) == (b.y <= y)) continue;
                    const float xi = a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x);
                    if (!(xi > x0 + 0.5f)) continue;   // left of every pixel asked for
                    const int way = b.y > a.y ? 1 : -1;
                    meets.emplace_back(xi, way);
                    winding += way;
                }
            }
            if (meets.empty()) continue;
            std::sort(meets.begin(), meets.end());
            RGBA *row = &px(c, 0, j);
            size_t next = 0;
            for (int i = x0; i <= x1;) {
                while (next < meets.size() && !(i + 0.5f < meets[next].first)) winding -= meets[next++].second;
                if (next == meets.size()) break;   // nothing right of here
                // Up to the next meeting every pixel is on the same side.
                int end = i + 1;
                while (end <= x1 && end + 0.5f < meets[next].first) ++end;
                if (evenOdd ? (winding & 1) != 0 : winding != 0) {
                    if (covers) {
                        std::fill(row + i, row + end, solid);
                    } else {
                        for (int k = i; k < end; ++k) {
                            if (!insideClip(c, k, j)) continue;
                            RGBA col = solid;
                            if (!plain) {
                                col = fillColorAt(c, k + s.devOffX, j + s.devOffY);
                                col.a = uint8_t(col.a * s.globalAlpha);
                            }
                            blendPixel(row[k], col, cpuGco(c));
                        }
                    }
                }
                i = end;
            }
        }
        cpuModified(c);
        return;
    }
    for (int j = y0; j <= y1; j++) {
        for (int i = x0; i <= x1; i++) {
            if (!insideClip(c, i, j)) continue;
            if (!insidePolygons(polys, i + 0.5f, j + 0.5f, evenOdd)) continue;
            // Paths sample gradients and patterns at device pixels.
            RGBA col = fillColorAt(c, i + s.devOffX, j + s.devOffY);
            col.a = uint8_t(col.a * s.globalAlpha);
            blendPixel(px(c, i, j), col, cpuGco(c));
        }
    }
    cpuModified(c);
}

void buildStrokeTriangles(const dom::CanvasStyle &s, std::vector<float> &out) {
    out.clear();
    if (!(s.lineWidth > 0)) return;
    const float scale = strokeWidthScale(s);
    const float hw = std::max(0.5f, s.lineWidth * 0.5f * scale);
    const Join join = s.lineJoin == "round" ? Join::Round
                    : s.lineJoin == "bevel" ? Join::Bevel : Join::Miter;
    const Cap cap = s.lineCap == "round" ? Cap::Round
                  : s.lineCap == "square" ? Cap::Square : Cap::Butt;
    std::vector<float> dash;
    for (float v : s.lineDash) dash.push_back(v * scale);
    float dashTotal = 0;
    for (float v : dash) dashTotal += v;
    for (size_t i = 0, n = subpathCount(s); i < n; ++i) {
        size_t b, e;
        bool closed;
        subpathRange(s, i, b, e, closed);
        if (e <= b) continue;
        std::vector<Pt> pts;
        pts.reserve(e - b + 1);
        for (size_t k = b; k < e; ++k) {
            Pt p;
            transformPt(s, s.pathX[k], s.pathY[k], p.x, p.y);
            pts.push_back(p);
        }
        if (dashTotal > 0 && pts.size() > 1) {
            std::vector<std::vector<Pt>> pieces;
            dashPolyline(pts, closed, dash, s.lineDashOffset * scale, pieces);
            for (auto &piece : pieces)
                strokePolyline(std::move(piece), false, hw, join, cap, s.miterLimit, out);
        } else {
            strokePolyline(std::move(pts), closed, hw, join, cap, s.miterLimit, out);
        }
    }
}

void strokePath(dom::Canvas *c) {
    settleRepaint();
    g_stats.strokeCalls++;
    normalizePath(c->state);
    const CanvasStyle &s = c->state;
    if (s.pathX.empty() || !(s.lineWidth > 0)) return;
    if (effects::active(s) && effects::strokePath(c)) return;

    c->version++;
    if (g_backend && g_backend->strokePath(c)) {
        g_stats.gpuStroke++;
        storeBlank(c, false);
        c->dirty = true;
        return;
    }

    if (!syncToCpu(c)) return;
    std::vector<float> tris;
    buildStrokeTriangles(s, tris);
    RGBA color = {s.strokeR, s.strokeG, s.strokeB, (uint8_t)(s.strokeA * s.globalAlpha)};
    rasterizeTriangles(c, tris, color);
    cpuModified(c);
}

void strokeRect(dom::Canvas *c, float x, float y, float w, float h) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h)) return;
    if (w == 0 && h == 0) return;
    dom::CanvasStyle &s = c->state;
    // strokeRect leaves the current path alone.
    std::vector<float> px0, py0;
    std::vector<uint32_t> ss0;
    std::vector<uint8_t> sc0;
    std::swap(px0, s.pathX);
    std::swap(py0, s.pathY);
    std::swap(ss0, s.subStart);
    std::swap(sc0, s.subClosed);
    const bool closed0 = s.pathClosed;
    if (w == 0 || h == 0) {
        newSubpath(s, x, y);
        pushPoint(s, x + w, y + h);
    } else {
        rectPath(c, x, y, w, h);
    }
    strokePath(c);
    dom::CanvasStyle &s2 = c->state;
    std::swap(px0, s2.pathX);
    std::swap(py0, s2.pathY);
    std::swap(ss0, s2.subStart);
    std::swap(sc0, s2.subClosed);
    s2.pathClosed = closed0;
}

void clipPath(dom::Canvas *c, bool evenOdd) {
    CanvasStyle &s = c->state;
    normalizePath(s);
    s.fillEvenOdd = evenOdd;
    const size_t count = std::min(s.pathX.size(), s.pathY.size());
    if (count < 3) return;

    // Canvas clipping is fixed in canvas/device coordinates at clip() time.
    // Pixi's CanvasMaskManager sets the mask world transform before building
    // the path, then restores/changes the CTM while the clip remains active.
    auto transform = [&s](float x, float y, float &outX, float &outY) {
        outX = s.m00 * x + s.m10 * y + s.m02;
        outY = s.m01 * x + s.m11 * y + s.m12;
    };

    float minX, minY;
    transform(s.pathX[0], s.pathY[0], minX, minY);
    float maxX = minX, maxY = minY;
    for (size_t i = 1; i < count; ++i) {
        float x, y;
        transform(s.pathX[i], s.pathY[i], x, y);
        minX = std::min(minX, x);
        maxX = std::max(maxX, x);
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);
    }

    // The current implementation represents the clip region as a rectangular
    // scissor/AABB, but Canvas clip() still intersects with the existing
    // clipping region rather than replacing it. This preserves nested Pixi
    // masks correctly for rectangular masks and conservatively for other
    // shapes until stencil/path clipping is implemented.
    if (s.clipping) {
        const float oldMaxX = s.clipX + s.clipW;
        const float oldMaxY = s.clipY + s.clipH;
        minX = std::max(minX, s.clipX);
        minY = std::max(minY, s.clipY);
        maxX = std::min(maxX, oldMaxX);
        maxY = std::min(maxY, oldMaxY);
    }

    s.clipping = true;
    s.clipX = minX;
    s.clipY = minY;
    s.clipW = std::max(0.0f, maxX - minX);
    s.clipH = std::max(0.0f, maxY - minY);
}

bool isPointInPath(dom::Canvas *c, float x, float y, bool evenOdd) {
    normalizePath(c->state);
    std::vector<std::vector<Pt>> polys;
    devicePolygons(c->state, polys);
    return insidePolygons(polys, x, y, evenOdd);
}

bool isPointInStroke(dom::Canvas *c, float x, float y) {
    normalizePath(c->state);
    std::vector<float> tris;
    buildStrokeTriangles(c->state, tris);
    for (size_t t = 0; t + 5 < tris.size(); t += 6)
        if (insideTriangle(x, y, &tris[t])) return true;
    return false;
}

void setTransform(dom::Canvas *c, float a, float b, float cc,
                  float d, float e, float f) {
    if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(cc) ||
        !std::isfinite(d) || !std::isfinite(e) || !std::isfinite(f))
        return;
    c->state.m00 = a; c->state.m10 = cc; c->state.m02 = e;
    c->state.m01 = b; c->state.m11 = d; c->state.m12 = f;
    updateHasTransform(c->state);
}

// Canvas 2D composes transforms on the right: M' = M * S.
// Matrix layout:
//   [ m00 m10 m02 ]   [ a c e ]
//   [ m01 m11 m12 ] = [ b d f ]
// so scaling X affects the first column (a,b), while scaling Y affects
// the second column (c,d).
void scaleTransform(dom::Canvas *c, float sx, float sy) {
    if (!std::isfinite(sx) || !std::isfinite(sy)) return;
    c->state.m00 *= sx;
    c->state.m01 *= sx;
    c->state.m10 *= sy;
    c->state.m11 *= sy;
    updateHasTransform(c->state);
}

// Canvas 2D translation is also post-multiplied: M' = M * T.
// Therefore the translation vector is expressed in the current basis.
void translateTransform(dom::Canvas *c, float tx, float ty) {
    if (!std::isfinite(tx) || !std::isfinite(ty)) return;
    c->state.m02 += c->state.m00 * tx + c->state.m10 * ty;
    c->state.m12 += c->state.m01 * tx + c->state.m11 * ty;
    updateHasTransform(c->state);
}

void multiplyTransform(dom::Canvas *c, float a, float b, float cc,
                       float d, float e, float f) {
    if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(cc) ||
        !std::isfinite(d) || !std::isfinite(e) || !std::isfinite(f))
        return;
    dom::CanvasStyle &s = c->state;
    const float m00 = s.m00, m01 = s.m01, m10 = s.m10, m11 = s.m11;
    s.m00 = m00 * a + m10 * b;
    s.m01 = m01 * a + m11 * b;
    s.m10 = m00 * cc + m10 * d;
    s.m11 = m01 * cc + m11 * d;
    s.m02 += m00 * e + m10 * f;
    s.m12 += m01 * e + m11 * f;
    updateHasTransform(s);
}

void rotateTransform(dom::Canvas *c, float angle) {
    if (!std::isfinite(angle)) return;
    const float cs = std::cos(angle), sn = std::sin(angle);
    multiplyTransform(c, cs, sn, -sn, cs, 0, 0);
}

void resetContext(dom::Canvas *c) {
    c->state = dom::CanvasStyle{};
    c->stack.clear();
    clearRect(c, 0, 0, c->width, c->height);
}

bool parseColor(const std::string &spec, uint8_t &r, uint8_t &g, uint8_t &b,
                uint8_t &a) {
    if (spec.empty()) { r = g = b = a = 0; return false; }
    dom::RGBA c;
    if (parseColorStrict(spec, c)) {
        r = c.r; g = c.g; b = c.b; a = c.a;
        return true;
    }
    r = g = b = 0; a = 255;
    return true; // unknown color -> black, don't fail boot
}

#include "canvas2d_effects.inc"

} // namespace canvas2d

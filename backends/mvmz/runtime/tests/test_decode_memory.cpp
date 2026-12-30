// Packed pictures (WebP, HPIC) decode while the game heap is full, from kernel
// memory (src/decode_memory.h), and in parts when even that is short. The pixels
// stay the same. With the old way (heapOnly) the same pictures fail.
#define ZSTD_STATIC_LINKING_ONLY
#include "../src/decode_memory.h"
#include "../src/hpic.h"
#include "../src/png_pack16.h"
#include <cstdio>
#include <map>
#include <vector>
#include <webp/encode.h>

extern "C" void *__libc_malloc(size_t);
extern "C" void *__libc_calloc(size_t, size_t);
static thread_local bool g_full = false;            // the game heap has no block over 48 KB
static constexpr size_t kPiece = 48u << 10;
extern "C" void *malloc(size_t n) { return g_full && n > kPiece ? nullptr : __libc_malloc(n); }
extern "C" void *calloc(size_t a, size_t b) { return g_full && a * b > kPiece ? nullptr : __libc_calloc(a, b); }

// Kernel memory: blocks of 256 KB and more keep 10 MB free, the last way 4 MB.
static size_t g_kernel = 0, g_live = 0, g_taken = 0, g_most = 0;
static std::map<void *, size_t> *g_blocks;
static void *kernelTake(size_t n, bool last) {
    n = (n + 4095) & ~(size_t)4095;
    if ((!last && n < (256u << 10)) || g_live + n + (last ? 4u << 20 : 10u << 20) > g_kernel) return nullptr;
    void *p = __libc_malloc(n);
    const bool full = g_full;
    g_full = false;
    (*g_blocks)[p] = n;
    g_full = full;
    g_live += n;
    g_taken += n;
    if (g_live > g_most) g_most = g_live;
    return p;
}
static bool kernelGive(void *p) {
    auto it = g_blocks->find(p);
    if (it == g_blocks->end()) return false;
    g_live -= it->second;
    g_blocks->erase(it);
    free(p);
    return true;
}
// Big C++ blocks come from there too, as on the Vita.
void *operator new(size_t n, const std::nothrow_t &) noexcept {
    if (g_full && n >= (256u << 10))
        if (void *p = kernelTake(n, false)) return p;
    return malloc(n);
}
void operator delete(void *p) noexcept { if (p && !(g_blocks && kernelGive(p))) free(p); }
void operator delete(void *p, size_t) noexcept { operator delete(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { operator delete(p); }

static int g_fails = 0;
static void check(bool ok, const char *what, const char *name) {
    if (!ok) { ++g_fails; std::printf("FAIL %s: %s\n", name, what); }
}

static std::vector<uint8_t> picture(int w, int h) {
    std::vector<uint8_t> px((size_t)w * h * 4);
    unsigned seed = w + h;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        seed = seed * 1103515245u + 12345u;
        uint8_t *p = &px[((size_t)y * w + x) * 4];
        const bool clear = ((x / 40) + (y / 40)) % 3 == 0;
        p[0] = clear ? 0 : (uint8_t)(x * 255 / w); p[1] = clear ? 0 : (uint8_t)(y * 3);
        p[2] = clear ? 0 : (uint8_t)((seed >> 16 & 31) + x / 8); p[3] = clear ? 0 : x % 7 ? 255 : 120;
    }
    return px;
}
static std::vector<uint8_t> header(int w, int h, int format, size_t raw) {
    std::vector<uint8_t> d = {'H', 'P', 'I', 'C', 1, (uint8_t)format, 0, 0};
    for (uint32_t v : {(uint32_t)w, (uint32_t)h, (uint32_t)w, (uint32_t)h, (uint32_t)raw})
        for (int s = 0; s < 32; s += 8) d.push_back((uint8_t)(v >> s));
    return d;
}

static std::vector<uint8_t> g_out;
static int g_w;
static uint8_t *place(void *, int w, int h) { g_out.assign((size_t)w * h * 4, 0); return g_out.data(); }
static uint8_t *row(void *, int y, int) { return g_out.data() + (size_t)y * g_w * 4; }

struct Case { const char *name; std::vector<uint8_t> file; int w, h; bool hpic; };
static bool decode(const Case &c, std::vector<uint8_t> &out) {
    g_w = c.w;
    g_out.assign((size_t)c.w * c.h * 4, 0);          // the picture itself is not what is tested here
    int w = 0, h = 0;
    decode_memory::refused = 0;
    g_full = true;
    const bool ok = c.hpic ? hpic_decode(c.file.data(), c.file.size(), 64, row, nullptr, nullptr) == 1
                           : ([&] {
        auto begin = [](void *, int, int) { return 1; };
        auto rows = [](void *, int y, int n, uint8_t *p) { memcpy(row(nullptr, y, n), p, (size_t)n * g_w * 4); return 1; };
        return host::decodePictureStrips(c.file.data(), c.file.size(), 64, begin, rows, nullptr) == 1;
    })();
    g_full = false;
    (void)w; (void)h;
    out = g_out;
    return ok;
}

int main() {
    g_blocks = new std::map<void *, size_t>;
    std::vector<Case> cases;
    const auto add = [&](const char *name, int w, int h, int kind) {
        const std::vector<uint8_t> px = picture(w, h);
        uint8_t *webp = nullptr;
        std::vector<uint8_t> file;
        if (kind == 3) {                             // 16-bit pixels under zstd
            std::vector<uint8_t> raw((size_t)w * h * 2);
            for (size_t i = 0; i < raw.size(); ++i) raw[i] = px[i * 2];
            file = header(w, h, HPIC_4444, raw.size());
            std::vector<uint8_t> z(ZSTD_compressBound(raw.size()));
            ZSTD_CCtx *cc = ZSTD_createCCtx();
            ZSTD_CCtx_setParameter(cc, ZSTD_c_windowLog, HPIC_MAX_WINDOW_LOG);
            z.resize(ZSTD_compress2(cc, z.data(), z.size(), raw.data(), raw.size()));
            ZSTD_freeCCtx(cc);
            file.insert(file.end(), z.begin(), z.end());
        } else {
            const size_t n = kind == 1 ? WebPEncodeLosslessRGBA(px.data(), w, h, w * 4, &webp)
                                       : WebPEncodeRGBA(px.data(), w, h, w * 4, 80.f, &webp);
            if (kind == 2) file = header(w, h, HPIC_WEBP, n);
            file.insert(file.end(), webp, webp + n);
            WebPFree(webp);
        }
        cases.push_back({name, file, w, h, kind >= 2});
    };
    add("animation sheet, lossless WebP 960x384", 960, 384, 1);
    add("tileset, lossless WebP 768x768", 768, 768, 1);
    add("lossy WebP 723x961", 723, 961, 0);
    add("body part, HPIC WebP 1440x810", 1440, 810, 2);
    add("odd size, HPIC WebP 1441x811", 1441, 811, 2);
    add("HPIC zstd 960x576", 960, 576, 3);

    decode_memory::testOutside = kernelTake;
    decode_memory::testGive = kernelGive;
    for (const Case &c : cases) {
        std::vector<uint8_t> want, got;
        // Plenty of memory.
        g_kernel = 1u << 30;
        check(decode(c, want), "plenty of memory", c.name);
        // The game heap is full and 24 MB of kernel memory are free.
        g_kernel = 24u << 20;
        g_taken = g_most = 0;
        check(decode(c, got) && got == want, "full heap, 24 MB outside", c.name);
        check(g_taken > 0 && g_live == 0, "all of it given back", c.name);
        // The old way.
        decode_memory::heapOnly = true;
        check(!decode(c, got) && decode_memory::refused > kPiece, "fails without kernel memory", c.name);
        decode_memory::heapOnly = false;
        // Too little for the whole picture: in parts, the same pixels.
        const size_t whole = g_most;
        size_t least = 0;
        for (size_t kb = whole >> 10; kb > 100; kb -= 100) {
            g_kernel = (4u << 20) + (kb << 10);
            if (!decode(c, got)) break;
            check(got == want, "same pixels in parts", c.name);
            check(g_live == 0, "given back after parts", c.name);
            least = kb;
        }
        std::printf("%-42s most %5zu KB, still works with %5zu KB\n", c.name, whole >> 10, least);
        // Nothing left at all: an answer, no crash.
        g_kernel = 0;
        check(!decode(c, got), "no memory at all", c.name);
        check(decode_memory::refused > 0 && g_live == 0, "says what was refused", c.name);
    }
    // A lossless WebP straight to 16-bit, as the picture workers do when short.
    {
        const Case &c = cases[1];
        g_kernel = 1u << 30;
        std::vector<uint8_t> px;
        decode(c, px);
        const uint8_t fmt = tex16::premultiplyAndClassify(px.data(), (size_t)c.w * c.h);
        std::vector<uint8_t> want((size_t)c.w * c.h * 2);
        tex16::pack(px.data(), want.data(), c.w, c.h, 0, fmt);
        png_pack16::Bytes out;
        uint8_t got = 0;
        g_kernel = 18u << 20;
        g_full = true;
        const bool ok = png_pack16::decode(c.file.data(), c.file.size(), c.w, c.h, out, got, nullptr);
        g_full = false;
        check(ok && got == fmt && out.size() == want.size() && std::equal(want.begin(), want.end(), out.data()),
              "16-bit in strips", c.name);
    }
    std::printf("decode memory: %d failures\n", g_fails);
    return g_fails != 0;
}

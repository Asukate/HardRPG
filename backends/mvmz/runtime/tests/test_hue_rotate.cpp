// hue_rotate.h: the colours against MV's own JS formula, and a tagged PNG
// decoding to them on every decoder path.
#include "../src/hue_rotate.h"
#include "../src/host_iface.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <zlib.h>

static int fails = 0;
static void check(bool ok, const char *what) { if (!ok) { ++fails; std::printf("FAIL %s\n", what); } }

// rpg_core.js, Bitmap.prototype.rotateHue, line for line.
static void stock(double offset, const uint8_t *in, uint8_t *out) {
    offset = std::fmod(std::fmod(offset, 360) + 360, 360);
    const double r = in[0], g = in[1], b = in[2];
    const double cmin = std::min(r, std::min(g, b)), cmax = std::max(r, std::max(g, b));
    double h = 0, s = 0; const double l = (cmin + cmax) / 2, delta = cmax - cmin;
    if (delta > 0) {
        if (r == cmax) h = 60 * std::fmod((g - b) / delta + 6, 6);
        else if (g == cmax) h = 60 * ((b - r) / delta + 2);
        else h = 60 * ((r - g) / delta + 4);
        s = delta / (255 - std::fabs(2 * l - 255));
    }
    h = std::fmod(h + offset, 360);
    const double c = (255 - std::fabs(2 * l - 255)) * s, x = c * (1 - std::fabs(std::fmod(h / 60, 2) - 1)), m = l - c / 2, cm = c + m, xm = x + m;
    double v[3];
    if (h < 60) { v[0] = cm; v[1] = xm; v[2] = m; } else if (h < 120) { v[0] = xm; v[1] = cm; v[2] = m; }
    else if (h < 180) { v[0] = m; v[1] = cm; v[2] = xm; } else if (h < 240) { v[0] = m; v[1] = xm; v[2] = cm; }
    else if (h < 300) { v[0] = xm; v[1] = m; v[2] = cm; } else { v[0] = cm; v[1] = m; v[2] = xm; }
    for (int i = 0; i < 3; ++i) out[i] = (uint8_t)std::nearbyint(std::min(255.0, std::max(0.0, v[i])));
}

static void chunk(std::vector<uint8_t> &png, const char *type, const std::vector<uint8_t> &d) {
    auto be = [&](uint32_t v) { for (int i = 3; i >= 0; --i) png.push_back((uint8_t)(v >> (8 * i))); };
    be((uint32_t)d.size()); const size_t at = png.size();
    png.insert(png.end(), type, type + 4); png.insert(png.end(), d.begin(), d.end());
    be((uint32_t)crc32(0, png.data() + at, (uInt)(d.size() + 4)));
}

int main() {
    const double hues[] = {30, 200, -45, 359.5, 725};
    for (double hue : hues) {
        hue_rotate::Rotator rot(hue);
        bool same = true;
        for (int r = 0; r < 256; r += 5) for (int g = 0; g < 256; g += 5) for (int b = 0; b < 256; b += 5) {
            uint8_t in[3] = {(uint8_t)r, (uint8_t)g, (uint8_t)b}, want[3], got[3] = {in[0], in[1], in[2]};
            stock(hue, in, want); rot.colour(got);
            if (std::memcmp(want, got, 3)) same = false;
        }
        check(same, "colours equal MV's formula");
    }
    const int w = 97, h = 150;
    std::vector<uint8_t> px((size_t)w * h * 4), raw;
    for (size_t i = 0; i < px.size(); ++i) px[i] = (uint8_t)(i * 2654435761u >> 21);
    for (size_t i = 3; i < px.size(); i += 28) px[i] = 0;
    for (int y = 0; y < h; ++y) { raw.push_back(0); raw.insert(raw.end(), px.begin() + (size_t)y * w * 4, px.begin() + (size_t)(y + 1) * w * 4); }
    uLongf zn = compressBound(raw.size()); std::vector<uint8_t> z(zn); compress(z.data(), &zn, raw.data(), raw.size()); z.resize(zn);
    std::vector<uint8_t> png = {137, 80, 78, 71, 13, 10, 26, 10};
    chunk(png, "IHDR", {0, 0, 0, (uint8_t)w, 0, 0, 0, (uint8_t)h, 8, 6, 0, 0, 0}); chunk(png, "IDAT", z); chunk(png, "IEND", {});
    SharedBytes plain{std::vector<uint8_t>(png)};
    std::vector<uint8_t> want = px;
    for (size_t i = 0; i < want.size(); i += 4) if (want[i + 3]) stock(200, &px[i], &want[i]);

    SharedBytes tagged = hue_rotate::tag(plain, 200);
    check(tagged.size() == plain.size() + 20 && hue_rotate::tagged(tagged.data(), tagged.size()) == 200, "tag");
    check(hue_rotate::tagged(plain.data(), plain.size()) == 0, "plain has no tag");
    check(hue_rotate::tag(plain, 0).empty() && hue_rotate::tag(plain, 360).empty() && hue_rotate::tag(tagged, 10).empty(), "nothing to tag");
    check(hue_rotate::tag(SharedBytes(std::vector<uint8_t>(100, 7)), 50).empty(), "not a PNG");

    struct Out { std::vector<uint8_t> px; int w = 0; };
    for (int pass = 0; pass < 2; ++pass) {
        const SharedBytes &src = pass ? tagged : plain; const std::vector<uint8_t> &exp = pass ? want : px;
        Out a, b; int ow = 0, oh = 0;
        int ok = host::decodeImageInto(src.data(), src.size(), &ow, &oh, [](void *c, int iw, int ih) { auto *o = (Out *)c; o->px.resize((size_t)iw * ih * 4); return o->px.data(); }, &a);
        check(ok == 1 && a.px == exp, "decodeImageInto");
        ok = host::decodePngStrips(src.data(), src.size(), 64, [](void *c, int iw, int) { ((Out *)c)->w = iw; return 1; },
            [](void *c, int, int n, uint8_t *rgba) { auto *o = (Out *)c; o->px.insert(o->px.end(), rgba, rgba + (size_t)o->w * n * 4); return 1; }, &b);
        check(ok == 1 && b.px == exp, "decodePngStrips");
        uint8_t *p = nullptr;
        check(host::decodeImage(src.data(), src.size(), &ow, &oh, &p) == 1 && std::memcmp(p, exp.data(), exp.size()) == 0, "decodeImage");
        host::freeImage(p);
    }
    std::puts(fails ? "FAILED" : "PASS");
    return fails != 0;
}

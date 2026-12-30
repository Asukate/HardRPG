// canvas.toDataURL(): what is written reads back as the same picture.
#include "canvas_encode.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++fails; } } while (0)

static std::vector<uint8_t> unbase64(const std::string &s) {
    std::vector<uint8_t> out; uint32_t v = 0; int bits = 0;
    for (char c : s) {
        int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26
              : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (d < 0) break;
        v = v << 6 | (uint32_t)d; bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((uint8_t)(v >> bits)); }
    }
    return out;
}

static std::vector<uint8_t> picture(int w, int h, bool clear) {
    std::vector<uint8_t> p((size_t)w * h * 4);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        uint8_t *q = &p[((size_t)y * w + x) * 4];
        q[0] = (uint8_t)(x * 255 / w); q[1] = (uint8_t)(y * 255 / h); q[2] = 90;
        q[3] = clear && x < w / 2 ? (uint8_t)(x * 2) : 255;
    }
    return p;
}

int main() {
    using namespace canvas_encode;
    const char *t = "abcde";
    CHECK(base64((const uint8_t *)t, 0).empty());
    CHECK(base64((const uint8_t *)t, 1) == "YQ==");
    CHECK(base64((const uint8_t *)t, 2) == "YWI=");
    CHECK(base64((const uint8_t *)t, 3) == "YWJj");
    CHECK(base64((const uint8_t *)t, 5) == "YWJjZGU=");
    uint8_t none[4] = {};
    CHECK(toDataUrl(none, 0, 5, "image/png", -1) == "data:,");
    for (const char *type : {"", "image/png", "image/webp"}) {
        const std::vector<uint8_t> want = picture(123, 45, true);
        std::vector<uint8_t> in = want;
        const std::string url = toDataUrl(in.data(), 123, 45, type, 0.5);
        const std::string head = "data:image/png;base64,";
        CHECK(url.compare(0, head.size(), head) == 0);
        const std::vector<uint8_t> file = unbase64(url.substr(head.size()));
        int w = 0, h = 0, n = 0;
        stbi_uc *got = stbi_load_from_memory(file.data(), (int)file.size(), &w, &h, &n, 4);
        CHECK(got && w == 123 && h == 45 && n == 4);
        CHECK(got && !std::memcmp(got, want.data(), want.size()));
        stbi_image_free(got);
    }
    size_t small = 0;
    for (double q : {0.3, 0.92, -1.0}) {
        std::vector<uint8_t> in = picture(200, 120, true);
        const std::string url = toDataUrl(in.data(), 200, 120, "image/JPEG", q);
        const std::string head = "data:image/jpeg;base64,";
        CHECK(url.compare(0, head.size(), head) == 0);
        if (q == 0.3) small = url.size(); else CHECK(url.size() > small);
        const std::vector<uint8_t> file = unbase64(url.substr(head.size()));
        int w = 0, h = 0, n = 0;
        stbi_uc *got = stbi_load_from_memory(file.data(), (int)file.size(), &w, &h, &n, 4);
        CHECK(got && w == 200 && h == 120);
        if (got) {
            const uint8_t *solid = got + (60 * 200 + 150) * 4, *left = got + (60 * 200 + 2) * 4;
            CHECK(std::abs(solid[0] - 191) < 14 && std::abs(solid[1] - 127) < 14 && std::abs(solid[2] - 90) < 14);
            CHECK(left[1] < 20 && left[2] < 20);   // nearly clear: black, not its hidden colour
        }
        stbi_image_free(got);
    }
    std::printf(fails ? "%d failed\n" : "canvas encode ok\n", fails);
    return fails != 0;
}

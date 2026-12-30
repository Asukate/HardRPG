#include "canvas_encode.h"

#include <cstdlib>
#include <vector>
#include <zlib.h>

static unsigned char *hrpgDeflate(unsigned char *data, int size, int *outSize, int) {
    uLongf n = compressBound((uLong)size);
    unsigned char *out = (unsigned char *)std::malloc(n);   // stb frees it
    if (!out) return nullptr;
    // Fast setting: this runs while the game waits for its save.
    if (compress2(out, &n, data, (uLong)size, 3) != Z_OK) { std::free(out); return nullptr; }
    *outSize = (int)n;
    return out;
}

#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STBIW_ZLIB_COMPRESS hrpgDeflate
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace canvas_encode {

std::string base64(const uint8_t *data, size_t size) {
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((size + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < size; i += 3) {
        const uint32_t v = (uint32_t)data[i] << 16 | (uint32_t)data[i + 1] << 8 | data[i + 2];
        const char q[4] = {k[v >> 18], k[v >> 12 & 63], k[v >> 6 & 63], k[v & 63]};
        out.append(q, 4);
    }
    if (i < size) {
        const bool two = i + 1 < size;
        const uint32_t v = (uint32_t)data[i] << 16 | (two ? (uint32_t)data[i + 1] << 8 : 0u);
        const char q[4] = {k[v >> 18], k[v >> 12 & 63], two ? k[v >> 6 & 63] : '=', '='};
        out.append(q, 4);
    }
    return out;
}

static void append(void *to, void *data, int size) {
    std::vector<uint8_t> &out = *(std::vector<uint8_t> *)to;
    out.insert(out.end(), (uint8_t *)data, (uint8_t *)data + size);
}

std::string toDataUrl(uint8_t *rgba, int w, int h, const std::string &type, double quality) {
    if (w <= 0 || h <= 0) return "data:,";
    std::string kind;
    for (char c : type) kind += c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    std::vector<uint8_t> file;
    const bool jpeg = kind == "image/jpeg";
    if (jpeg) {
        for (size_t i = 0, n = (size_t)w * (size_t)h * 4u; i < n; i += 4) {
            const unsigned a = rgba[i + 3];
            if (a == 255) continue;
            for (int k = 0; k < 3; ++k) rgba[i + k] = (uint8_t)((rgba[i + k] * a + 127) / 255);
        }
        const int q = quality >= 0.0 && quality <= 1.0 ? (int)(quality * 100.0 + 0.5) : 92;
        if (!stbi_write_jpg_to_func(append, &file, w, h, 4, rgba, q < 1 ? 1 : q)) return "";
    } else if (!stbi_write_png_to_func(append, &file, w, h, 4, rgba, w * 4)) {
        return "";
    }
    return (jpeg ? "data:image/jpeg;base64," : "data:image/png;base64,") + base64(file.data(), file.size());
}

}

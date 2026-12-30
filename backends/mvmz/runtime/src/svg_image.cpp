// SVG pictures, drawn once at their own size (NanoSVG: shapes, plain colours
// and gradients; no text, filters or embedded pictures).
#include "svg_image.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include "../third_party/nanosvg/nanosvg.h"
#include "../third_party/nanosvg/nanosvgrast.h"

namespace svg_image {

bool isSvg(const uint8_t *data, size_t size) {
    size_t i = size >= 3 && !std::memcmp(data, "\xef\xbb\xbf", 3) ? 3 : 0;
    while (i < size && std::strchr(" \t\r\n", data[i]) && data[i]) ++i;
    if (i >= size || data[i] != '<') return false;
    // The tag may follow a declaration and comments.
    const std::string head((const char *)data + i, std::min<size_t>(size - i, 4096));
    return head.find("<svg") != std::string::npos;
}

bool decode(const uint8_t *data, size_t size, int *w, int *h,
            uint8_t *(*alloc)(void *, int, int), void *ctx) {
    if (size > (4u << 20)) return false;
    std::string text((const char *)data, size);   // the parser writes into it
    NSVGimage *image = nsvgParse(&text[0], "px", 96.f);
    if (!image) return false;
    bool ok = false;
    const float fw = image->width, fh = image->height;
    if (fw >= 0.5f && fh >= 0.5f && fw <= 4096.f && fh <= 4096.f) {
        *w = (int)std::lround(fw);
        *h = (int)std::lround(fh);
        NSVGrasterizer *r = nsvgCreateRasterizer();
        uint8_t *out = r ? alloc(ctx, *w, *h) : nullptr;
        if (out) {
            nsvgRasterize(r, image, 0, 0, 1.f, out, *w, *h, *w * 4);
            ok = true;
        }
        if (r) nsvgDeleteRasterizer(r);
    }
    nsvgDelete(image);
    return ok;
}

} // namespace svg_image

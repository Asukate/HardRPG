#pragma once
#include <cstddef>
#include <cstdint>

namespace svg_image {

// True for the text of an SVG picture.
bool isSvg(const uint8_t *data, size_t size);
// Draws it at its own size: straight RGBA from alloc(ctx, w, h). False when it
// cannot be read, has no size, or alloc returns null.
bool decode(const uint8_t *data, size_t size, int *w, int *h,
            uint8_t *(*alloc)(void *ctx, int w, int h), void *ctx);

} // namespace svg_image

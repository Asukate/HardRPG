#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>
#include <zlib.h>

namespace canvas_backing {
// Room for `more` bytes at the end of `out`, growing by a quarter instead of
// doubling. The Vita build has no exceptions: `canAlloc` is asked before each
// new block, so a full heap means "no compressed copy" and not an abort.
inline bool growFor(std::vector<uint8_t> &out, size_t more, size_t limit,
                    bool (*canAlloc)(size_t)) {
    const size_t required = out.size() + more;
    if (limit && required > limit) return false;
    if (required <= out.capacity()) return true;
    size_t want = std::max(required, out.capacity() + std::max<size_t>(out.capacity() / 4, 64u << 10));
    if (limit) want = std::min(want, limit);
    if (canAlloc && !canAlloc(want)) {
        if (want == required || !canAlloc(required)) return false;
        want = required;
    }
    out.reserve(want);
    return true;
}

// Leave output untouched on failure. A nonzero limit bounds both output size
// and vector capacity, so poorly compressible pixels retain their raw backing.
inline bool compress(const uint8_t *pixels, size_t bytes, size_t limit,
                     std::vector<uint8_t> &output, bool (*canAlloc)(size_t) = nullptr) {
    if (bytes > std::numeric_limits<uInt>::max()) return false;
    z_stream stream = {};
    if (deflateInit(&stream, 1) != Z_OK) return false;
    stream.next_in = const_cast<Bytef *>(pixels);
    stream.avail_in = static_cast<uInt>(bytes);
    std::vector<uint8_t> compressed;
    uint8_t chunk[16384];
    int result;
    do {
        stream.next_out = chunk;
        stream.avail_out = sizeof(chunk);
        result = deflate(&stream, Z_FINISH);
        if (result != Z_OK && result != Z_STREAM_END) {
            deflateEnd(&stream); return false;
        }
        const size_t produced = sizeof(chunk) - stream.avail_out;
        if (!growFor(compressed, produced, limit, canAlloc)) {
            deflateEnd(&stream); return false;
        }
        compressed.insert(compressed.end(), chunk, chunk + produced);
    } while (result != Z_STREAM_END);
    deflateEnd(&stream);
    output.swap(compressed);
    return true;
}
} // namespace canvas_backing

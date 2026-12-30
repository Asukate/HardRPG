#pragma once
// GPU blocks of a packed picture (hpic.h, BC1/BC3) as tiles the graphics chip
// reads directly, instead of unpacking them to dithered 16-bit pixels.
//
// Only for pictures the packer marked (bit 0 of byte 6 of the header), which it
// does where the game just draws them. Older packed games have no marks. Anything
// that needs the pixels decodes the file as before.
//
// vitaGL stores blocks in textures whose sides are powers of two, so every
// tile keeps the smallest such rectangle around what it shows. Where that
// needs more memory than today's trimmed 16-bit tile, the tile stays 16-bit.
#include "hpic.h"
#include "tile_boxes.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace gpu_blocks {
enum : uint8_t { kBC1 = 4, kBC3 = 5 };   // PrepackedTile::texFmt, next to tex16's
inline bool isBlocks(uint8_t fmt) { return fmt == kBC1 || fmt == kBC3; }
// Graphics memory of a stored rectangle.
inline size_t bytesOf(uint8_t fmt, int w, int h) {
    return fmt == kBC1 ? (size_t)w * h / 2u : fmt == kBC3 ? (size_t)w * h : (size_t)w * h * 2u;
}
// Smaller pictures would gain little, and are often read by the CPU.
constexpr uint64_t kMinPixels = 262144;
inline bool marked(const uint8_t *data, size_t size) { return hpic_is(data, size) && (data[6] & 1); }
inline int po2(int v) { int p = 8; while (p < v) p *= 2; return p; }

// Writes a tile's blocks in the order the graphics chip reads them in (both
// sides powers of two: Morton order in squares of the shorter side, one square
// after another). from(x, y): that block. Done where the picture is decoded, so
// that the thread that draws only copies.
inline uint32_t evenBits(uint32_t v) {
    v &= 0x55555555u;
    v = (v | v >> 1) & 0x33333333u; v = (v | v >> 2) & 0x0f0f0f0fu;
    v = (v | v >> 4) & 0x00ff00ffu; return (v | v >> 8) & 0xffffu;
}
template <class From>
void place(uint8_t *to, uint32_t size, uint32_t bw, uint32_t bh, From &&from) {
    const uint32_t side = std::min(bw, bh);
    for (uint32_t s = 0; s < bw * bh / (side * side); ++s) {
        const uint32_t x0 = bw > bh ? s * side : 0, y0 = bw > bh ? 0 : s * side;
        for (uint32_t i = 0; i < side * side; ++i, to += size)
            std::memcpy(to, from(x0 + evenBits(i >> 1), y0 + evenBits(i)), size);
    }
}

// Nothing to see and nothing to add: alpha 0 everywhere, colour black.
inline bool blank3(const uint8_t *b) {
    if (b[0] | b[1] | b[8] | b[9] | b[10] | b[11]) return false;
    uint64_t bits = 0;
    std::memcpy(&bits, b + 2, 6);
    return !(bits & (bits >> 1) & (bits >> 2) & 0x249249249249ull);   // index 7 means 255 here
}

// Rows of blocks in (4 pixel rows each), finished rows of tiles out.
class Tiler {
    int w_ = 0, h_ = 0, tile_ = 0, fmt_ = 0, bw_ = 0;
    size_t size_ = 0;
    bool trim_ = true;
    bool (*ask_)(size_t) = nullptr;
    std::vector<uint8_t> band_;
    std::vector<dom::RGBA> px_;

    // One tile. `src`: its first block; `cols` x `rows` blocks exist.
    bool make(const uint8_t *src, int tw, int th, int y0, canvas2d::PrepackedTile &out) {
        const int cols = (tw + 3) / 4, rows = (th + 3) / 4;
        const size_t line = (size_t)bw_ * size_;
        int x0 = 0, x1 = cols - 1, r0 = 0, r1 = rows - 1;
        if (fmt_ == kBC3 && trim_) {
            x0 = cols; x1 = -1; r0 = rows; r1 = -1;
            for (int r = 0; r < rows; ++r) {
                const uint8_t *row = src + r * line;
                int a = 0, b = cols - 1;
                while (a < cols && blank3(row + a * size_)) ++a;
                if (a == cols) continue;
                while (blank3(row + b * size_)) --b;
                x0 = std::min(x0, a); x1 = std::max(x1, b);
                r0 = std::min(r0, r); r1 = r;
            }
        }
        out.tw = tw; out.th = th; out.texFmt = (uint8_t)fmt_;
        out.box = canvas2d::TileBox();
        std::vector<uint8_t>().swap(out.packed16);
        if (x1 < x0) return true;   // blank
        // One blank block around the contents, where the picture has one.
        x0 = std::max(0, x0 - 1); r0 = std::max(0, r0 - 1);
        x1 = std::min(cols - 1, x1 + 1); r1 = std::min(rows - 1, r1 + 1);
        const int W = po2((x1 - x0 + 1) * 4) / 4, H = po2((r1 - r0 + 1) * 4) / 4;
        x0 = std::max(0, std::min(x0, cols - W));
        r0 = std::max(0, std::min(r0, rows - H));
        const size_t bytes = (size_t)W * H * size_;

        // Today's tile: worth it where the powers of two waste too much.
        const size_t whole = (size_t)tw * th;
        if (bytes >= (size_t)(x1 - x0) * (r1 - r0) * 16u * 2u || bytes >= whole * 2u) {
            if (ask_ && !ask_(whole * 4u)) return false;
            px_.resize(whole);
            std::vector<uint8_t> group((size_t)cols * 16u * 4u);
            for (int r = 0; r < rows; ++r) {
                const int n = std::min(4, th - r * 4);
                hpic_rows_bc(src + r * line, group.data(), tw, n, fmt_ == kBC1 ? HPIC_BC1 : HPIC_BC3);
                std::memcpy(static_cast<void *>(px_.data() + (size_t)r * 4 * tw), group.data(), (size_t)tw * n * 4u);
            }
            canvas2d::TileExtent seen;
            tex16::premultiplyAndClassify(reinterpret_cast<uint8_t *>(px_.data()), whole);
            const uint8_t f16 = tex16::classify(reinterpret_cast<const uint8_t *>(px_.data()), whole);
            for (int y = 0; y < th; ++y) seen.addRow(px_.data() + (size_t)y * tw, tw, y);
            const canvas2d::TileBox b = trim_ ? seen.box(tw, th) : canvas2d::TileBox{0, 0, tw, th};
            if ((size_t)b.w * b.h * 2u <= bytes)
                return canvas2d::packTile(px_.data(), (size_t)tw, tw, th, y0, f16, b, ask_, out);
        }
        if (ask_ && !ask_(bytes)) return false;
        out.box = {x0 * 4, r0 * 4, W * 4, H * 4, (uint8_t)fmt_};
        out.packed16.resize(bytes);
        // Past the picture's edge its last blocks repeat: smoothing there
        // reads what the edge itself shows.
        place(out.packed16.data(), (uint32_t)size_, (uint32_t)W, (uint32_t)H, [&](uint32_t x, uint32_t y) {
            return src + std::min(r0 + (int)y, rows - 1) * line + std::min(x0 + (int)x, cols - 1) * size_;
        });
        return true;
    }

public:
    int cols = 0, rows = 0;

    // Finished(row of tiles, its tiles): may take them; false stops.
    template <class Finished>
    bool run(const uint8_t *data, size_t size, int tile, bool trim, bool (*ask)(size_t), Finished &&finished) {
        HpicInfo info;
        if (!hpic_info(data, size, &info) || (info.format != HPIC_BC1 && info.format != HPIC_BC3) ||
            (tile & (tile - 1)) || tile < 8)
            return false;
        w_ = info.storedWidth; h_ = info.storedHeight; tile_ = tile; trim_ = trim; ask_ = ask;
        fmt_ = info.format == HPIC_BC1 ? kBC1 : kBC3;
        size_ = fmt_ == kBC1 ? 8 : 16;
        bw_ = (w_ + 3) / 4;
        cols = (w_ + tile - 1) / tile; rows = (h_ + tile - 1) / tile;
        const size_t bandBytes = (size_t)bw_ * size_ * ((std::min(tile, h_) + 3) / 4);
        if (ask && !ask(bandBytes)) return false;
        band_.resize(bandBytes);
        ZSTD_DStream *z = ZSTD_createDStream();
        if (!z) return false;
        ZSTD_DCtx_setParameter(z, ZSTD_d_windowLogMax, HPIC_MAX_WINDOW_LOG);
        ZSTD_inBuffer in = {data + HPIC_HEADER, size - HPIC_HEADER, 0};
        std::vector<canvas2d::PrepackedTile> done((size_t)cols);
        bool ok = true;
        for (int ty = 0; ok && ty < rows; ++ty) {
            const int th = std::min(tile, h_ - ty * tile);
            ZSTD_outBuffer out = {band_.data(), (size_t)bw_ * size_ * ((th + 3) / 4), 0};
            while (ok && out.pos < out.size) {
                const size_t before = in.pos + out.pos;
                const size_t rc = ZSTD_decompressStream(z, &out, &in);
                ok = !ZSTD_isError(rc) && (in.pos + out.pos != before || out.pos == out.size);
            }
            for (int tx = 0; ok && tx < cols; ++tx)
                ok = make(band_.data() + (size_t)tx * (tile / 4) * size_, std::min(tile, w_ - tx * tile), th,
                          ty * tile, done[tx]);
            ok = ok && finished(ty, done);
        }
        ZSTD_freeDStream(z);
        return ok;
    }
};
} // namespace gpu_blocks

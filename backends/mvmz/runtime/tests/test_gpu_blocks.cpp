// The packer's GPU blocks, cut into tiles, show the same pixels as the decoded
// file (gpu_blocks.h), and lie in the order the graphics chip reads.
#include "gpu_blocks.h"
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <random>

using Bytes = std::vector<uint8_t>;
static size_t g_refuseFrom = SIZE_MAX;
static bool canAlloc(size_t n) { return n < g_refuseFrom; }

static Bytes picture(int w, int h, int sw, int sh, int fmt, std::mt19937 &r, bool mark) {
    const size_t block = fmt == HPIC_BC1 ? 8 : 16, bw = (sw + 3) / 4, bh = (sh + 3) / 4;
    Bytes raw(bw * bh * block, 0);
    const size_t x0 = r() % bw, y0 = r() % bh, x1 = x0 + r() % (bw - x0), y1 = y0 + r() % (bh - y0);
    for (size_t y = 0; y < bh; ++y)
        for (size_t x = 0; x < bw; ++x)
            if (fmt == HPIC_BC1 || (x >= x0 && x <= x1 && y >= y0 && y <= y1))
                for (size_t k = 0; k < block; ++k) raw[(y * bw + x) * block + k] = (uint8_t)r();
    // Opaque pictures only have blocks of four colours.
    if (fmt == HPIC_BC1)
        for (size_t i = 0; i < raw.size(); i += 8) if (raw[i + 1] <= raw[i + 3]) { raw[i + 1] = 0xff; raw[i + 3] = 0; }
    Bytes out(HPIC_HEADER + ZSTD_compressBound(raw.size()));
    std::memcpy(out.data(), "HPIC", 4);
    out[4] = 1; out[5] = (uint8_t)fmt; out[6] = mark; out[7] = 0;
    const uint32_t v[5] = {(uint32_t)w, (uint32_t)h, (uint32_t)sw, (uint32_t)sh, (uint32_t)raw.size()};
    std::memcpy(&out[8], v, sizeof v);
    out.resize(HPIC_HEADER + ZSTD_compress(&out[HPIC_HEADER], out.size() - HPIC_HEADER, raw.data(), raw.size(), 1));
    return out;
}
static Bytes decode(const Bytes &file, int w, int h) {
    struct C { Bytes px; int w; } c{Bytes((size_t)w * h * 4), w};
    assert(hpic_decode_stored(file.data(), file.size(), 64, [](void *p, int y, int) -> uint8_t * {
        C *c = (C *)p; return &c->px[(size_t)y * c->w * 4]; }, nullptr, &c));
    return c.px;
}

int main() {
    std::mt19937 r(3);
    size_t inBlocks = 0, plain = 0, blank = 0;
    for (int round = 0; round < 160; ++round) {
        const int fmt = round & 1 ? HPIC_BC3 : HPIC_BC1, tile = 64;
        const int sw = 1 + r() % 300, sh = 1 + r() % 200, w = round % 3 ? sw : sw * 4 / 3, h = round % 3 ? sh : sh * 4 / 3;
        const Bytes file = picture(w, h, sw, sh, fmt, r, true), px = decode(file, sw, sh);
        assert(gpu_blocks::marked(file.data(), file.size()));
        gpu_blocks::Tiler t;
        assert(t.run(file.data(), file.size(), tile, true, canAlloc, [&](int ty, std::vector<canvas2d::PrepackedTile> &band) {
            for (int tx = 0; tx < (int)band.size(); ++tx) {
                const auto &q = band[tx];
                assert(q.tw == std::min(tile, sw - tx * tile) && q.th == std::min(tile, sh - ty * tile));
                Bytes seen;
                if (gpu_blocks::isBlocks(q.texFmt) && q.box.w) {
                    ++inBlocks;
                    assert(q.box.blocks == q.texFmt && q.packed16.size() == gpu_blocks::bytesOf(q.texFmt, q.box.w, q.box.h));
                    assert(!(q.box.w & (q.box.w - 1)) && !(q.box.h & (q.box.h - 1)) && q.box.w >= 8 && q.box.h >= 8);
                    const size_t size = fmt == HPIC_BC1 ? 8 : 16, row = q.box.w / 4 * size;
                    // Morton order: y in the even bits, x in the odd ones, squares of the shorter side.
                    Bytes lines(q.packed16.size());
                    const uint32_t bw = q.box.w / 4, bh = q.box.h / 4, side = std::min(bw, bh);
                    for (uint32_t y = 0; y < bh; ++y)
                        for (uint32_t x = 0; x < bw; ++x) {
                            uint32_t at = 0;
                            for (uint32_t b = 0; side >> (b + 1); ++b)
                                at |= (y >> b & 1) << (2 * b) | (x >> b & 1) << (2 * b + 1);
                            at += (bw > bh ? x / side : y / side) * side * side;
                            std::memcpy(&lines[((size_t)y * bw + x) * size], &q.packed16[at * size], size);
                        }
                    seen.resize((size_t)q.box.w * q.box.h * 4);
                    for (int y = 0; y < q.box.h; y += 4)
                        hpic_rows_bc(&lines[y / 4 * row], &seen[(size_t)y * q.box.w * 4], q.box.w, 4, fmt);
                } else if (q.box.w) ++plain; else ++blank;
                for (int y = 0; y < q.th; ++y)
                    for (int x = 0; x < q.tw; ++x) {
                        const uint8_t *want = &px[((size_t)(ty * tile + y) * sw + tx * tile + x) * 4];
                        const int bx = x - q.box.x, by = y - q.box.y;
                        const bool in = bx >= 0 && by >= 0 && bx < q.box.w && by < q.box.h;
                        if (!in) assert(!want[3] && !want[0] && !want[1] && !want[2]);
                        else if (!seen.empty()) assert(!std::memcmp(want, &seen[((size_t)by * q.box.w + bx) * 4], 4));
                    }
            }
            return true;
        }));
        assert(t.cols == (sw + tile - 1) / tile && t.rows == (sh + tile - 1) / tile);
        g_refuseFrom = 16;   // no memory: refused, the ordinary way follows
        assert(!t.run(file.data(), file.size(), tile, true, canAlloc, [](int, std::vector<canvas2d::PrepackedTile> &) { return true; }));
        g_refuseFrom = SIZE_MAX;
        const Bytes cut(file.begin(), file.begin() + file.size() / 2);
        assert(!t.run(cut.data(), cut.size(), tile, true, canAlloc, [](int, std::vector<canvas2d::PrepackedTile> &) { return true; }));
        const Bytes old = picture(w, h, sw, sh, fmt, r, false);
        assert(!gpu_blocks::marked(old.data(), old.size()));
    }
    std::printf("gpu blocks: %zu tiles in blocks, %zu ordinary, %zu blank\n", inBlocks, plain, blank);
    assert(inBlocks > 100 && plain > 20 && blank > 5);
}

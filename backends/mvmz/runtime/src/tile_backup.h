#pragma once
// A small compressed copy of a picture's tiles (tile_boxes.h). A picture that
// had to leave graphics memory comes back from it in a few milliseconds;
// decoding its PNG again took 100-180 ms on the Vita, and a figure of two
// dozen layers stopped a battle for two seconds.
#include "canvas2d.h"
#include "canvas_backing.h"
#include "gpu_blocks.h"
#include <atomic>
#include <cstring>

namespace tile_backup {
constexpr size_t kMaxRaw = 1u << 20, kMaxPacked = 384u << 10, kMaxTotal = 8u << 20;
inline std::atomic<size_t> g_total{0};   // bytes of all copies alive

struct Entry { int32_t tw, th, x, y, w, h, fmt; };

// Empty: too large to be worth it, or no memory. The PNG remains.
inline SharedBytes pack(const std::vector<canvas2d::PrepackedTile> &tiles,
                        bool (*canAlloc)(size_t) = nullptr) {
    size_t raw = 0;
    for (const auto &t : tiles) raw += t.packed16.size();
    const size_t head = 4 + tiles.size() * sizeof(Entry);
    if (tiles.empty() || raw > kMaxRaw || g_total.load() >= kMaxTotal) return {};
    if (canAlloc && !canAlloc(raw + head + (320u << 10))) return {};   // zlib's own tables too
    std::vector<uint8_t> px;
    px.reserve(raw);
    for (const auto &t : tiles) px.insert(px.end(), t.packed16.begin(), t.packed16.end());
    std::vector<uint8_t> zip;
    if (raw && !canvas_backing::compress(px.data(), raw, kMaxPacked, zip, canAlloc)) return {};
    std::vector<uint8_t>().swap(px);
    const size_t size = head + zip.size();
    if (canAlloc && !canAlloc(size)) return {};
    uint8_t *out = static_cast<uint8_t *>(malloc(size));
    if (!out) return {};
    const uint32_t n = (uint32_t)tiles.size();
    std::memcpy(out, &n, 4);
    for (size_t i = 0; i < tiles.size(); ++i) {
        const auto &t = tiles[i];
        const Entry e = {t.tw, t.th, t.box.x, t.box.y, t.box.w, t.box.h, t.texFmt};
        std::memcpy(out + 4 + i * sizeof e, &e, sizeof e);
    }
    if (!zip.empty()) std::memcpy(out + head, zip.data(), zip.size());
    g_total += size;
    return SharedBytes::adopt(out, size, [out, size] { free(out); g_total -= size; });
}

inline bool unpack(const SharedBytes &in, std::vector<canvas2d::PrepackedTile> &tiles,
                   bool (*canAlloc)(size_t) = nullptr) {
    tiles.clear();
    uint32_t n = 0;
    if (in.size() < 4) return false;
    std::memcpy(&n, in.data(), 4);
    const size_t head = 4 + (size_t)n * sizeof(Entry);
    if (n > 4096 || in.size() < head) return false;
    std::vector<canvas2d::PrepackedTile> out(n);
    size_t raw = 0;
    for (uint32_t i = 0; i < n; ++i) {
        Entry e;
        std::memcpy(&e, in.data() + 4 + i * sizeof e, sizeof e);
        auto &t = out[i];
        t.tw = e.tw; t.th = e.th; t.texFmt = (uint8_t)e.fmt;
        t.box = {e.x, e.y, e.w, e.h, gpu_blocks::isBlocks(t.texFmt) ? t.texFmt : (uint8_t)0};
        const size_t bytes = gpu_blocks::bytesOf(t.texFmt, e.w, e.h);
        raw += bytes;
        if (raw > kMaxRaw || (canAlloc && !canAlloc(bytes))) return false;
        t.packed16.resize(bytes);
    }
    if (raw) {
        z_stream z = {};
        if (inflateInit(&z) != Z_OK) return false;
        z.next_in = const_cast<Bytef *>(in.data() + head);
        z.avail_in = (uInt)(in.size() - head);
        bool ok = true;
        for (auto &t : out) {
            if (t.packed16.empty()) continue;
            z.next_out = t.packed16.data();
            z.avail_out = (uInt)t.packed16.size();
            const int rc = inflate(&z, Z_SYNC_FLUSH);
            if ((rc != Z_OK && rc != Z_STREAM_END) || z.avail_out) { ok = false; break; }
        }
        inflateEnd(&z);
        if (!ok) return false;
    }
    tiles.swap(out);
    return true;
}
} // namespace tile_backup

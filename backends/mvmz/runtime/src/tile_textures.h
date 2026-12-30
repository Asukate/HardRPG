#pragma once
#include "canvas2d.h"
#include "shared_bytes.h"
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace canvas2d {

// The Vita may load one PNG through several URLs. Keep distinct canvas state
// and CPU bytes. Only the immutable names of a finished GPU upload are shared.
// The backend must delete or quarantine them exactly once, on last release.
class TileTextures {
    struct Set {
        std::vector<uint32_t> names;   // 0: a blank tile without a texture
        std::vector<TileBox> boxes;    // stored part of each tile; empty: whole tiles
        uint64_t bytes = 0;            // graphics memory, when `boxes` is set
    };
    std::shared_ptr<const Set> set;

public:
    bool empty() const { return !set; }
    size_t size() const { return set ? set->names.size() : 0; }
    const uint32_t *data() const { return set->names.data(); }
    uint32_t operator[](size_t i) const { return set->names[i]; }
    bool shared() const { return set.use_count() > 1; }
    // Stored part of tile i, which is tw x th pixels.
    TileBox box(size_t i, int tw, int th) const {
        return set->boxes.empty() ? TileBox{0, 0, tw, th} : set->boxes[i];
    }
    // This canvas's share; `total` is the size of whole tiles.
    uint64_t attributedBytes(uint64_t total) const {
        if (!set) return 0;
        return (set->boxes.empty() ? total : set->bytes) / set.use_count();
    }
    void take(std::vector<uint32_t> &&ids) {
        auto s = std::make_shared<Set>();
        s->names = std::move(ids);
        set = std::move(s);
    }
    void take(std::vector<uint32_t> &&ids, std::vector<TileBox> &&boxes, uint64_t bytes) {
        auto s = std::make_shared<Set>();
        s->names = std::move(ids);
        s->boxes = std::move(boxes);
        s->bytes = bytes;
        set = std::move(s);
    }
    void reset() { set.reset(); }
};

inline bool sameEncodedTiles(const SharedBytes &a, const SharedBytes &b) {
    return !a.empty() && a.size() == b.size() &&
           (a.data() == b.data() || !std::memcmp(a.data(), b.data(), a.size()));
}

} // namespace canvas2d

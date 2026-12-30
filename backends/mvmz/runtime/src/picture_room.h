#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// Which pictures give their memory back, and when a failed allocation may be
// tried again. No graphics calls here, so the PC tests cover it.
namespace picture_room {

struct Candidate {
    uint64_t bytes;
    uint32_t lastUsed;
    bool gameHeap;   // lies in the game heap instead of the graphics pools
    size_t id;
};

// Game heap ones first (everything else needs that room too), then big before
// small ones, then least recently used, until `wanted` bytes or `most` pictures.
inline std::vector<size_t> choose(std::vector<Candidate> all, uint64_t wanted, size_t most) {
    static constexpr uint64_t kSmall = 512u << 10;
    std::sort(all.begin(), all.end(), [](const Candidate &a, const Candidate &b) {
        if (a.gameHeap != b.gameHeap) return a.gameHeap;
        const bool as = a.bytes < kSmall, bs = b.bytes < kSmall;
        if (as != bs) return bs;
        return a.lastUsed < b.lastUsed;
    });
    std::vector<size_t> out;
    uint64_t got = 0;
    for (const Candidate &c : all) {
        if (got >= wanted || out.size() >= most) break;
        got += c.bytes;
        out.push_back(c.id);
    }
    return out;
}

// A texture did not fit: pictures are retired at the next frame boundary and
// their memory is back once the GPU is surely done with them.
class Request {
public:
    void ask(uint64_t bytes) { wanted_ = std::max(wanted_, bytes); }
    // Bytes to free now; 0 while an earlier round is still on its way.
    uint64_t due() const { return waiting_ ? 0 : wanted_; }
    // `count` pictures were retired. None: the usual long wait stays in force.
    void retired(unsigned count, uint32_t now, uint32_t quarantine) {
        wanted_ = 0;
        waiting_ = count != 0;
        ready_ = now + quarantine + 1u;
    }
    // True once, when the retired memory is back and failures may try again.
    bool takeReady(uint32_t now) {
        if (!waiting_ || (int32_t)(now - ready_) < 0) return false;
        waiting_ = false;
        return true;
    }

private:
    uint64_t wanted_ = 0;
    uint32_t ready_ = 0;
    bool waiting_ = false;
};

// Pictures only the map before this one showed. Graphics memory under 8 MB starts
// a collection of script garbage (gc_rules.h), which frees none of them: in
// Fear & Hunger 2 they were 12.9 of 32 MB. They go before it gets that far.
class LeftMap {
public:
    static constexpr uint64_t kMove = 16u << 20;    // graphics memory left: move them out
    static constexpr uint64_t kRetire = 12u << 20;  // and here give them up
    static constexpr uint32_t kIdle = 600;          // 10 s, so a quick way back costs nothing

    void changed(uint32_t now) { at_ = now; any_ = true; }
    bool due(uint64_t vramFree, uint32_t now) const {
        return any_ && vramFree < kMove && now - at_ >= kIdle;
    }
    // Last drawn before the change (the render thread may be a frame behind).
    bool leftover(uint32_t lastUsed, uint32_t now) const {
        return any_ && now - lastUsed >= kIdle && (int32_t)(lastUsed - at_) <= 2;
    }

private:
    uint32_t at_ = 0;
    bool any_ = false;
};

// "Scene_Map>Scene_Map": another map. A battle or a menu comes back to this one.
inline bool leavesMap(const char *change) {
    return change && std::strcmp(change, "Scene_Map>Scene_Map") == 0;
}

} // namespace picture_room

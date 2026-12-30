#pragma once
// Run-length packing for canvases that wait unused (hidden windows, old
// layers). They are mostly blank or flat, so whole rows of equal pixels become
// one pair of words; both directions only copy words, so a canvas can be
// packed in small slices between frames and comes back in milliseconds.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace canvas_park {
// Words: a header (top bit: run, low bits: pixels), then one pixel for a run
// or the pixels themselves.
constexpr uint32_t kRun = 0x80000000u;
constexpr uint32_t kMaxCount = 0x7fffffffu;
constexpr size_t kMinRun = 4;

class Packer {
public:
    // `limitWords`: give up when the packed copy would be larger than this.
    void start(size_t limitWords, bool (*canAlloc)(size_t) = nullptr) {
        std::vector<uint32_t>().swap(out);
        limit = limitWords;
        ask = canAlloc;
        runLeft = 0;
        failed = noMemory = false;
    }
    // The last packing stopped because the heap was full, not because of the
    // picture: worth another try later.
    bool outOfMemory() const { return noMemory; }
    bool add(const uint32_t *px, size_t n) {
        size_t i = 0;
        while (i < n && !failed) {
            const uint32_t v = px[i];
            size_t j = i + 1;
            while (j < n && px[j] == v) ++j;
            const size_t len = j - i;
            // Continue the run the last slice ended with.
            if (runLeft && v == runPixel && runLeft + len <= kMaxCount) {
                runLeft += len;
                i = j;
                continue;
            }
            endRun();
            if (len >= kMinRun) {
                runPixel = v;
                runLeft = len;
                i = j;
                continue;
            }
            // Different pixels up to the next run.
            const size_t from = i;
            while (i < n) {
                size_t k = i + 1;
                while (k < n && px[k] == px[i] && k - i < kMinRun) ++k;
                if (k - i >= kMinRun) break;
                i = k;
            }
            if (!room(1 + (i - from))) break;
            out.push_back((uint32_t)(i - from));
            out.insert(out.end(), px + from, px + i);
        }
        return !failed;
    }
    bool finish(std::vector<uint32_t> &result) {
        endRun();
        if (failed) return false;
        result.swap(out);
        std::vector<uint32_t>().swap(out);
        return true;
    }

private:
    std::vector<uint32_t> out;
    size_t limit = 0, runLeft = 0;
    uint32_t runPixel = 0;
    bool (*ask)(size_t) = nullptr;
    bool failed = false, noMemory = false;

    void endRun() {
        if (!runLeft) return;
        const size_t n = runLeft;
        runLeft = 0;
        if (!room(2)) return;
        out.push_back(kRun | (uint32_t)n);
        out.push_back(runPixel);
    }
    // The Vita build has no exceptions: ask before every new block.
    bool room(size_t more) {
        if (failed) return false;
        const size_t need = out.size() + more;
        if (need > limit) { failed = true; return false; }
        if (need <= out.capacity()) return true;
        size_t want = out.capacity() + out.capacity() / 2 + 1024;
        if (want < need) want = need;
        if (want > limit) want = limit;
        if (ask && !ask(want * 4)) { failed = noMemory = true; return false; }
        out.reserve(want);
        return true;
    }
};

// Writes w x h pixels, each row `stride` pixels after the last. False when the
// packed words do not describe exactly that many pixels.
inline bool unpack(const std::vector<uint32_t> &in, uint32_t *dst, size_t w, size_t h,
                   size_t stride) {
    size_t x = 0, y = 0, at = 0;
    while (at < in.size()) {
        const uint32_t head = in[at++];
        const bool run = (head & kRun) != 0;
        size_t n = head & kMaxCount;
        if (run ? at >= in.size() : in.size() - at < n) return false;
        const uint32_t v = run ? in[at] : 0;
        const uint32_t *lit = in.data() + at;
        at += run ? 1 : n;
        while (n) {
            if (y >= h) return false;
            const size_t k = n < w - x ? n : w - x;
            uint32_t *d = dst + y * stride + x;
            if (run) for (size_t i = 0; i < k; ++i) d[i] = v;
            else { std::memcpy(d, lit, k * 4); lit += k; }
            x += k;
            n -= k;
            if (x == w) { x = 0; ++y; }
        }
    }
    return y == h && x == 0;
}
} // namespace canvas_park

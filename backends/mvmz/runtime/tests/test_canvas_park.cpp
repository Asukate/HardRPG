#include "canvas_park.h"
#include <algorithm>
#include <cstdio>
#include <random>

static bool deny(size_t) { return false; }

int main() {
    std::mt19937 rng(7);
    unsigned checks = 0;
    for (int round = 0; round < 4000; ++round) {
        const size_t w = 1 + rng() % 90, h = 1 + rng() % 40, stride = (w + 7) & ~size_t(7);
        std::vector<uint32_t> px(w * h);
        const unsigned kind = rng() % 5;   // blank, flat, text-like, noise, tiny runs
        uint32_t v = 0;
        for (auto &p : px) {
            if (kind == 1) v = 0xff102030u;
            else if (kind == 2) { if (rng() % 9 == 0) v = rng() % 3 ? 0u : rng(); }
            else if (kind == 3) v = rng();
            else if (kind == 4) { if (rng() % 3 == 0) v = rng() % 2; }
            p = v;
        }
        canvas_park::Packer packer;
        packer.start(px.size() * 2 + 8);
        for (size_t at = 0; at < px.size();) {   // random slices
            const size_t n = std::min(px.size() - at, (size_t)(1 + rng() % (w * 5)));
            if (!packer.add(px.data() + at, n)) return 1;
            at += n;
        }
        std::vector<uint32_t> packed;
        if (!packer.finish(packed)) return 2;
        std::vector<uint32_t> back(stride * h, 0xdeadbeefu);
        if (!canvas_park::unpack(packed, back.data(), w, h, stride)) return 3;
        for (size_t y = 0; y < h; ++y)
            for (size_t x = 0; x < stride; ++x)
                if (back[y * stride + x] != (x < w ? px[y * w + x] : 0xdeadbeefu)) return 4;
        if (kind < 2 && px.size() >= canvas_park::kMinRun) {   // one flat colour: one run
            std::vector<uint32_t> flat;
            packer.start(16);
            if (!packer.add(px.data(), px.size()) || !packer.finish(flat) || flat.size() != 2) return 5;
        }
        // Too few or too many pixels, and cut data, are refused.
        if (canvas_park::unpack(packed, back.data(), w, h - 1, stride)) return 6;
        std::vector<uint32_t> cut(packed.begin(), packed.end() - 1);
        if (canvas_park::unpack(cut, back.data(), w, h, stride)) return 7;
        ++checks;
    }
    // Noise is not worth packing, and a full heap means no copy, not an abort.
    std::vector<uint32_t> noise(64 * 64);
    for (auto &p : noise) p = rng();
    std::vector<uint32_t> packed;
    canvas_park::Packer packer;
    packer.start(noise.size() / 3);
    if (packer.add(noise.data(), noise.size()) || packer.finish(packed) || !packed.empty()) return 8;
    if (packer.outOfMemory()) return 10;   // the picture's fault, not the heap's
    packer.start(noise.size() * 2, deny);
    if (packer.add(noise.data(), noise.size()) || packer.finish(packed)) return 9;
    if (!packer.outOfMemory()) return 11;
    packer.start(4);
    if (packer.outOfMemory()) return 12;
    printf("ok %u\n", checks);
}

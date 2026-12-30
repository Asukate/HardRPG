#pragma once
// Working memory of the picture decoders (zstd, libwebp, rows being scaled).
//
// It came from plain malloc: the game heap alone, which is full in a big game
// while 20-36 MB of kernel memory are free. A lossless WebP needs the whole
// 32-bit picture in one block for that, so packed games lost pictures
// (Karryn's Prison, 17 in one battle). Asks the kernel first for big blocks,
// the game heap, then the kernel for whatever size.
#include <cstddef>
#include <cstdlib>
#ifdef VITA
#include "vita_mem.h"
#endif

namespace decode_memory {

inline bool heapOnly = false;                  // ux0:/data/runtime_picture_heap_only.flag
inline thread_local size_t refused = 0;        // bytes of the last request that failed

#ifdef VITA
inline void *outside(size_t n, bool last) {
    if (last) return vita_mem::allocLast(n);
    return n >= vita_mem::kLargeThreshold ? vita_mem::allocLarge(n) : nullptr;
}
inline bool giveOutside(void *p) { return vita_mem::freeIfLarge(p); }
#else
// PC tests play the kernel.
inline void *(*testOutside)(size_t n, bool last) = nullptr;
inline bool (*testGive)(void *) = nullptr;
inline void *outside(size_t n, bool last) { return testOutside ? testOutside(n, last) : nullptr; }
inline bool giveOutside(void *p) { return testGive && testGive(p); }
#endif

inline void *take(size_t n) {
    if (!n) n = 1;
    if (!heapOnly)
        if (void *p = outside(n, false)) return p;
    if (void *p = std::malloc(n)) return p;
    if (!heapOnly)
        if (void *p = outside(n, true)) return p;
    refused = n;
    return nullptr;
}
inline void give(void *p) {
    if (p && !giveOutside(p)) std::free(p);
}
inline void *takeFor(void *, size_t n) { return take(n); }
inline void giveFor(void *, void *p) { give(p); }

}  // namespace decode_memory

#define HPIC_MALLOC(n) decode_memory::take(n)
#define HPIC_FREE(p) decode_memory::give(p)
#define HPIC_ZSTD_MEMORY {decode_memory::takeFor, decode_memory::giveFor, nullptr}

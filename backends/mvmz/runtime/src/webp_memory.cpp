// libwebp's own blocks from decode_memory.h. On the Vita the linker sends every
// call from its other files here (--wrap); on the PC the test program's
// functions stand in front of the shared library's.
#include "decode_memory.h"
#include <cstdint>
#include <cstring>

#ifdef VITA
#define NAME(x) __wrap_##x
#else
#define NAME(x) x
#endif

extern "C" {
void *NAME(WebPSafeMalloc)(uint64_t count, size_t size) {
    const uint64_t n = count * size;
    if (!n || (size && n / size != count) || n > (1u << 30)) return nullptr;
    return decode_memory::take((size_t)n);
}
void *NAME(WebPSafeCalloc)(uint64_t count, size_t size) {
    void *p = NAME(WebPSafeMalloc)(count, size);
    if (p) std::memset(p, 0, (size_t)(count * size));
    return p;
}
void NAME(WebPSafeFree)(void *p) { decode_memory::give(p); }
void NAME(WebPFree)(void *p) { decode_memory::give(p); }
}

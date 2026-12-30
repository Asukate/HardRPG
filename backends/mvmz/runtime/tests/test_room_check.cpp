// vita_mem::canAlloc tells the truth when the game heap is full. GCC removes a
// malloc that is only compared and freed, so it used to say yes to everything.
#include "../src/vita_mem.h"
#include <cstdio>
#include <cstdlib>

extern "C" void *__libc_malloc(size_t);
static size_t g_largest = SIZE_MAX, g_kernel = 0;
extern "C" void *malloc(size_t n) { return n > g_largest ? nullptr : __libc_malloc(n); }

int main() {
    int fails = 0;
    const auto want = [&](const char *what, bool got, bool expected) {
        if (got != expected) { ++fails; fprintf(stderr, "FAIL %s: %d\n", what, (int)got); }
    };
    using namespace vita_mem;
    hostKernel.freeBytes = [] { return g_kernel; };
    want("roomy heap", canAlloc(3u << 20), true);
    g_largest = 100u << 10;
    want("full heap, no kernel memory", canAlloc(1400u << 10), false);
    want("a small block still fits", canAlloc(64u << 10), true);
    want("largest block", largestHeapBlock() == (96u << 10), true);
    g_kernel = 22u << 20;
    want("full heap, 22 MB of kernel memory", canAlloc(3500u << 10), true);
    want("a small block from the kernel", canAlloc(180u << 10), true);
    smallBlocks = false;
    want("the same, switched off", canAlloc(180u << 10), false);
    smallBlocks = true;
    want("more than the kernel can give", canAlloc(13u << 20), false);
    want("the same for a picture on screen", canAllocLast(13u << 20), true);
    g_kernel = 11u << 20;
    want("kernel memory kept for the system", canAlloc(3500u << 10), false);
    alwaysRoom = true;
    want("old way", canAlloc(3500u << 10), true);
    if (!fails) puts("room check: ok");
    return fails != 0;
}

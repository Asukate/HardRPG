#!/usr/bin/env python3
"""Run the real Vita allocation wrappers with a full C heap.

Every size must still be served while the kernel has memory: small ones, Ruby heap pages,
large blocks and the sizes where one path hands over to the next. Contents survive realloc,
everything can be freed, and vitaGL's unused memory is asked for only once the rest is gone.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parent.parent
text = (root / 'src/vita_stubs.cpp').read_text()
start = text.index("/* vitaGL sets 56 MB of main memory aside")
end = text.index('/* Every failed C++ allocation names its size', start)
source = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <map>
#include <vector>
#include "small-overflow.h"
#define SCE_KERNEL_MEMBLOCK_TYPE_USER_RW 1
#define SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW 2
struct SceKernelFreeMemorySizeInfo { int size, size_user, size_cdram, size_phycont; };
static int user, phycont, tail, releases, userAtRelease;
struct Block { void *p; int type, size; };
static std::map<int, Block> blocks;
static int nextUid;
int sceKernelGetFreeMemorySize(SceKernelFreeMemorySizeInfo *i) { i->size_user = user; i->size_phycont = phycont; return 0; }
int sceKernelAllocMemBlock(const char *, int type, size_t n, void *) {
    int &left = type == 1 ? user : phycont;
    if ((int)n > left) return -1;
    left -= n; void *p = aligned_alloc(4096, n); memset(p, 0xee, n);
    blocks[++nextUid] = {p, type, (int)n}; return nextUid;
}
int sceKernelGetMemBlockBase(int uid, void **p) { *p = blocks.at(uid).p; return 0; }
int sceKernelFreeMemBlock(int uid) { Block b = blocks.at(uid); (b.type == 1 ? user : phycont) += b.size; free(b.p); blocks.erase(uid); return 0; }
int sceKernelDelayThread(int) { return 0; }
extern "C" uint32_t vglReleaseRamPoolTail(void) { int n = tail; if (n) { ++releases; userAtRelease = user; } user += n; tail = 0; return n; }
struct AssetPrefetch { static bool releaseMemoryNoWait() { return false; } };
static void vitaNoteFailedAlloc(const char *, size_t, void *) {}
static bool full;
extern "C" {
void *__real_malloc(size_t n) { return full ? nullptr : malloc(n); }
void *__real_calloc(size_t a, size_t b) { return full ? nullptr : calloc(a, b); }
void *__real_realloc(void *p, size_t n) { return full ? nullptr : realloc(p, n); }
void *__real_memalign(size_t a, size_t n) { return full ? nullptr : memalign(a, n); }
void __real_free(void *p) { free(p); }
size_t __real_malloc_usable_size(void *p) { return malloc_usable_size(p); }
struct _reent;
void *__real__calloc_r(_reent *, size_t a, size_t b) { return full ? nullptr : calloc(a, b); }
}
''' + text[start:end] + r'''
static bool all(const void *p, int c, size_t n) { for (size_t i = 0; i < n; ++i) if (((const unsigned char *)p)[i] != c) return false; return true; }
int main() {
    user = 300 << 20; phycont = 12 << 20; tail = 0; full = true;
    /* Every size around the hand-over, and a spread of the rest. */
    std::vector<size_t> sizes;
    for (size_t n = 1; n < 20000; n += n > 16200 && n < 16500 ? 1 : 97) sizes.push_back(n);
    for (size_t n = 20000; n < 3000000; n = n * 3 / 2) sizes.push_back(n);
    for (size_t n : sizes) {
        unsigned char *p = (unsigned char *)__wrap_malloc(n); assert(p); memset(p, 0x5a, n);
        unsigned char *c = (unsigned char *)__wrap_calloc(1, n); assert(c && all(c, 0, n));
        assert(__wrap_malloc_usable_size(p) >= n);
        for (size_t m : {n + 1, n * 2, n / 2 + 1}) {
            unsigned char *q = (unsigned char *)__wrap_realloc(p, m); assert(q);
            assert(all(q, 0x5a, m < n ? m : n)); memset(q, 0x5a, m); p = q;
            if (m < n) break;
            unsigned char *b = (unsigned char *)__wrap_realloc(p, n); assert(b && all(b, 0x5a, n)); p = b;
        }
        __wrap_free(p); __wrap_free(c);
    }
    /* More large blocks than the old table held. */
    std::vector<void *> many;
    for (int i = 0; i < 1500; ++i) { void *p = __wrap_malloc(17000); assert(p); many.push_back(p); }
    for (void *p : many) __wrap_free(p);
    /* The C library's own request. */
    void *own = __wrap__calloc_r(nullptr, 1, 100); assert(own && all(own, 0, 100));
    /* Ruby pages: kernel memory down to the last 6 MB, the contiguous area down to 4 MB, then no more. */
    user = 40 << 20; tail = 0; std::vector<void *> pages;
    while (void *p = __wrap_memalign(16384, 16384)) { assert(!((uintptr_t)p & 16383)); memset(p, 1, 16384); pages.push_back(p); assert(pages.size() < 20000); }
    assert(user >= 6 << 20 && user < 7 << 20 && phycont == 4 << 20);
    /* vitaGL's memory was not touched until now, and gives the next page. */
    tail = 56 << 20; assert(!releases);
    void *page = __wrap_memalign(16384, 16384); assert(page && releases == 1 && userAtRelease < 7 << 20);
    __wrap_free(page); for (void *p : pages) __wrap_free(p);
    /* Freed pages serve again without new blocks. */
    size_t held = blocks.size(); for (size_t i = 0; i < pages.size(); ++i) assert(__wrap_memalign(16384, 16384)); assert(blocks.size() == held);
    printf("PASS: %zu sizes, 1500 blocks, %zu Ruby pages on a full C heap\n", sizes.size(), pages.size());
}
'''
with tempfile.TemporaryDirectory(prefix='hardrpg-heap-full-') as name:
    cpp = Path(name) / 'heap.cpp'
    cpp.write_text(source)
    exe = Path(name) / 'heap'
    subprocess.run(['c++', '-std=c++14', '-O1', '-g', '-w', '-I', str(root / 'src'), str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=120)

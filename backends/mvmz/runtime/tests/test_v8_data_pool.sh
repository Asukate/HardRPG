#!/bin/bash
# The V8 page allocator of platform-vita.cc on the PC, against a simulated Vita
# kernel: nearly full memory, failing kernel calls, three threads.
# Usage: tests/test_v8_data_pool.sh [platform-vita.cc] [address,undefined|thread]
set -e
src="${1:-$(dirname "$0")/../../v8/vita-src/platform-vita.cc}"
dir=$(mktemp -d); trap 'rm -rf "$dir"' EXIT
o="$dir/pool"
{ cat <<'C'
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#include <vector>
#include <atomic>
#include <unistd.h>
typedef int SceUID; typedef unsigned SceSize;
struct SceKernelFreeMemorySizeInfo { int size, size_user, size_cdram, size_phycont; };
#define SCE_KERNEL_MEMBLOCK_TYPE_USER_RW 0
static std::mutex km; static std::map<int, std::pair<void*, size_t>> blocks; static int nextUid = 1; static size_t kfree_ = 0, minFree = ~0ul; static int failEvery = 0, nAlloc = 0;
static int sceKernelGetFreeMemorySize(SceKernelFreeMemorySizeInfo *i) { std::lock_guard<std::mutex> g(km); i->size_user = (int)kfree_; return 0; }
static SceUID sceKernelAllocMemBlock(const char*, int, SceSize n, void*) { std::lock_guard<std::mutex> g(km); if (n > kfree_ || (failEvery && ++nAlloc % failEvery == 0)) return -1; void *p = aligned_alloc(4096, n); kfree_ -= n; if (kfree_ < minFree) minFree = kfree_; blocks[nextUid] = {p, n}; return nextUid++; }
static int sceKernelGetMemBlockBase(SceUID u, void **p) { std::lock_guard<std::mutex> g(km); *p = blocks[u].first; return 0; }
static int sceKernelFreeMemBlock(SceUID u) { std::lock_guard<std::mutex> g(km); auto it = blocks.find(u); if (it == blocks.end()) { puts("BAD FREE"); _exit(3); } kfree_ += it->second.second; free(it->second.first); blocks.erase(it); return 0; }
static void sceKernelDelayThread(unsigned us) { usleep(us); }
static size_t cacheBytes = 0;
size_t v8_vita_reclaim_caches(size_t want) { std::lock_guard<std::mutex> g(km); size_t f = std::min(want, cacheBytes); f &= ~4095ul; cacheBytes -= f; kfree_ += f; return f; }
static size_t v8_vita_data_bytes = 136u << 20;
static int v8_vita_heap_pages = 1;
// the game heap: at most heapLeft bytes, counted
static std::mutex hm; static std::map<void*, size_t> heapBlocks; static size_t heapLeft = 0;
static void *gameHeapAlign(size_t al, size_t n) { std::lock_guard<std::mutex> g(hm); if (n > heapLeft) return nullptr; void *p = nullptr; if (posix_memalign(&p, al, n)) return nullptr; heapLeft -= n; heapBlocks[p] = n; return p; }
static void gameHeapFree(void *p) { std::lock_guard<std::mutex> g(hm); auto it = heapBlocks.find(p); if (it == heapBlocks.end()) { puts("BAD HEAP FREE"); _exit(4); } heapLeft += it->second; free(p); heapBlocks.erase(it); }
#define memalign gameHeapAlign
constexpr size_t kPage = 4096;
C
sed -n '/^class VitaDataPool {/,/^};/p' "$src" | sed 's/__asm__ volatile("yield" ::: "memory");/std::this_thread::yield();/; s/FreeGameHeap(void\* p) { free(p); }/FreeGameHeap(void* p) { gameHeapFree(p); }/'
cat <<'C'
int main() {
  int bad = 0;
  { // images left 14 MB: V8 asks for one 256 KB heap page
    VitaDataPool p; kfree_ = 14u << 20; cacheBytes = 0; void *a = p.Alloc(256 << 10, 256 << 10);
    printf("14 MB free, no caches: page %s\n", a ? "given" : "REFUSED (V8 ends the game)"); bad += !a; if (a) p.Free(a, 256 << 10); p.TrimIdle(0); }
  { // 10 MB free but 30 MB of droppable caches
    VitaDataPool p; kfree_ = 10u << 20; cacheBytes = 30u << 20; void *a = p.Alloc(256 << 10, 256 << 10); size_t left = kfree_;
    printf("10 MB free, 30 MB caches: page %s, %zu MB left free\n", a ? "given" : "REFUSED (V8 ends the game)", left >> 20); bad += !a || left < (12u << 20); if (a) p.Free(a, 256 << 10); p.TrimIdle(0); }
  { // the emulator's stop: 5 MB outside, 70 MB free in the game heap
    VitaDataPool p; kfree_ = 5u << 20; cacheBytes = 0; heapLeft = 70u << 20; std::vector<void*> v; int got = 0;
    for (int i = 0; i < 40; ++i) if (void *a = p.Alloc(256 << 10, 256 << 10)) { got += (uintptr_t)a % (256 << 10) == 0; memset(a, 1, 256 << 10); v.push_back(a); }
    const size_t used = (70u << 20) - heapLeft; void *big = p.Alloc(3u << 20, 4096);
    // memory outside comes back: new pages come from there again
    kfree_ = 60u << 20; void *b = p.Alloc(4u << 20, 4096); const bool outside = kfree_ < (60u << 20);
    printf("5 MB outside, 70 in the game heap: %d of 40 pages, %zu MB of the heap; 3 MB block %s; later from outside: %s\n", got, used >> 20, big ? "given" : "REFUSED", outside ? "yes" : "NO"); bad += got != 40 || used > (11u << 20) || !big || !b || !outside;
    for (void *a : v) p.Free(a, 256 << 10); if (big) p.Free(big, 3u << 20); if (b) p.Free(b, 4u << 20); p.TrimIdle(0);
    if (heapLeft != 70u << 20 || kfree_ != 60u << 20 || p.live_bytes() || p.heap_bytes()) { puts("not all given back"); ++bad; } }
  { // the whole game heap can be used, as long as it lasts
    VitaDataPool p; kfree_ = 40u << 20; heapLeft = 80u << 20; std::vector<void*> v; while (void *a = p.Alloc(256 << 10, 256 << 10)) v.push_back(a);
    printf("40 MB outside, 80 in the game heap: %zu MB of pages, %zu MB of the heap left\n", v.size() / 4, heapLeft >> 20); bad += v.size() / 4 < 110 || heapLeft >= (1u << 20);
    for (void *a : v) p.Free(a, 256 << 10); p.TrimIdle(0); bad += heapLeft != 80u << 20 || kfree_ != 40u << 20; }
 { // the test switch: game heap first, then the kernel
    VitaDataPool p; kfree_ = 60u << 20; heapLeft = 2u << 20; v8_vita_heap_pages = 2; std::vector<void*> v; for (int i = 0; i < 12; ++i) v.push_back(p.Alloc(256 << 10, 256 << 10)); v8_vita_heap_pages = 1;
    printf("heap first: %zu MB of it, then the kernel: %s\n", p.heap_bytes() >> 20, kfree_ < (60u << 20) ? "yes" : "NO"); bad += p.heap_bytes() != 2u << 20 || kfree_ == 60u << 20; for (void *a : v) p.Free(a, 256 << 10); p.TrimIdle(0); }
  { // switched off, and no room anywhere: refused as before
    VitaDataPool p; kfree_ = 5u << 20; heapLeft = 70u << 20; v8_vita_heap_pages = 0; void *a = p.Alloc(256 << 10, 256 << 10); v8_vita_heap_pages = 1; heapLeft = 100 << 10; void *b = p.Alloc(256 << 10, 256 << 10);
    printf("off: %s, heap full: %s\n", a ? "GIVEN" : "refused", b ? "GIVEN" : "refused"); bad += a || b; }
  heapLeft = 20u << 20;
  { // three threads, near-full memory, failing kernel calls, trims from outside
    static VitaDataPool p; kfree_ = 90u << 20; cacheBytes = 0; failEvery = 7; minFree = ~0ul; const size_t start = kfree_; std::atomic<int> wrong{0}, refused{0}; std::atomic<bool> stop{false};
    auto work = [&](int seed) { std::mt19937 r(seed); std::vector<std::pair<uint8_t*, size_t>> v; const uint8_t tag = (uint8_t)(seed * 37 + 1);
      for (int i = 0; i < 60000; ++i) {
        if (v.size() < 60 && r() % 2) { size_t n = r() % 12 == 0 ? (1 + r() % 1500) * 4096 : r() % 3 ? 256 << 10 : (1 + r() % 16) * 4096; size_t al = r() % 2 ? 256 << 10 : 4096; auto *a = (uint8_t*)p.Alloc(n, al);
          if (!a) { refused++; continue; } if ((uintptr_t)a % al) wrong++; a[0] = tag; a[n - 1] = tag; a[n / 2] = tag; v.push_back({a, n}); }
        else if (!v.empty()) { size_t k = r() % v.size(); auto [a, n] = v[k]; if (a[0] != tag || a[n - 1] != tag || a[n / 2] != tag) wrong++; p.Free(a, n); v[k] = v.back(); v.pop_back(); } }
      for (auto &[a, n] : v) p.Free(a, n); };
    std::thread t1(work, 1), t2(work, 2), t3(work, 3), tr([&] { while (!stop) { p.TrimIdle(0); usleep(200); } }); t1.join(); t2.join(); t3.join(); stop = true; tr.join(); p.TrimIdle(0);
    printf("3 threads: wrong=%d refused=%d lowest free=%zu MB, leaked=%zd bytes, live=%zu\n", (int)wrong, (int)refused, minFree >> 20, (ssize_t)(start - kfree_), p.live_bytes()); bad += wrong != 0 || kfree_ != start || p.live_bytes() || heapLeft != 20u << 20; }
  return bad ? 1 : 0; }
C
} > "$o.cpp"
g++ -O1 -g -fsanitize="${2:-address,undefined}" -w "$o.cpp" -o "$o" -lpthread
timeout 80 "$o"

#pragma once

#include <cstddef>
#include <cstdint>

namespace vita_mem {

// C++ / buffer allocations at or above this threshold route to dedicated
// Vita kernel MMU memory blocks (sceKernelAllocMemBlock USER_RW, 4 KB pages)
// so large transient and persistent buffers never fragment newlib's flat
// contiguous heap and return physical pages immediately to the kernel on free.
constexpr size_t kLargeThreshold = 256u * 1024u;

// Always keep this much kernel user RAM untouched for Vita OS services,
// thread stacks, sockets, and SceHttp.
constexpr size_t kKernelOsReserve = 10u * 1024u * 1024u;

// Cap concurrent large memblocks well below Vita's per-process UID limit.
constexpr unsigned kMaxLargeBlocks = 256u;

using ReclaimFn = size_t (*)(size_t wantBytes);

// Enable kernel MMU routing once the newlib heap bounds are established and
// vitaGL has finished sizing its pools.
void enableLargeAlloc(uintptr_t newlibLo, uintptr_t newlibHi);
bool largeAllocEnabled() noexcept;

// Whether p lies in the game heap (false until enableLargeAlloc).
bool inGameHeap(const void *p) noexcept;

// Allocate a 4 KB-aligned kernel USER_RW memblock when bytes >= kLargeThreshold
// and kernel user headroom permits. Returns nullptr if declined or unavailable
// (caller should fall back to malloc or invoke reclaimCaches()).
void *allocLarge(size_t bytes) noexcept;

// The last kernel memory, for an allocation that would otherwise end the game:
// any size (4 KB at least), and only `keep` bytes stay for the system.
constexpr size_t kLastReserve = 4u * 1024u * 1024u;
void *allocLast(size_t bytes, size_t keep = kLastReserve) noexcept;

// For a block below kLargeThreshold that the full game heap refused: a kernel
// block of its own, as long as the usual reserve stays and enough block ids are
// left for the big ones. ux0:/data/runtime_no_small_blocks.flag turns it off.
constexpr size_t kSmallestBlock = 4096u;
constexpr unsigned kMaxBlocksForSmall = 192u;
extern bool smallBlocks;
void *allocSmall(size_t bytes) noexcept;

#ifdef VITA
// Whether the calling thread holds this kernel mutex.
bool holdsMutex(int id) noexcept;
#endif

// Fast O(1) check: if p is outside the newlib heap and belongs to a kernel
// large block, frees the block back to the Vita kernel and returns true.
// Returns false in ~2 instructions for all newlib heap pointers.
bool freeIfLarge(void *p) noexcept;

// Whether `bytes` can be allocated right now: kernel memory first, then the game
// heap. Until 0.8 it always said yes on the Vita: GCC removes a malloc whose
// result is only compared and freed. ux0:/data/runtime_old_room_check.flag
// brings that back (alwaysRoom).
bool canAlloc(size_t bytes) noexcept;
extern bool alwaysRoom;
// For a picture the screen needs: may use kernel memory down to kLastReserve.
bool canAllocLast(size_t bytes) noexcept;
// Whether the game heap itself has a free block of this size.
bool heapFits(size_t bytes) noexcept;
size_t largestHeapBlock() noexcept;   // exact to 16 KB, 64 MB at most

#ifndef VITA
// PC tests play the kernel.
struct HostKernel {
    size_t (*freeBytes)() = nullptr;
};
extern HostKernel hostKernel;
#endif

// Current free kernel user RAM reported by sceKernelGetFreeMemorySize.
size_t kernelUserFreeBytes() noexcept;

// Usable kernel user headroom above kKernelOsReserve.
size_t kernelUserHeadroomBytes() noexcept;

// Register a thread-safe, non-blocking cache trim callback invoked before
// reporting allocation failure (must use try_lock and never allocate).
void registerReclaimHook(ReclaimFn fn) noexcept;

// Run registered cache trim hooks until wantBytes have been freed or all hooks
// are exhausted. Re-entrancy guarded per thread.
size_t reclaimCaches(size_t wantBytes) noexcept;

// Telemetry counters for [mem] diagnostics.
size_t largeBytesLive() noexcept;
size_t largeBytesPeak() noexcept;
unsigned largeBlocksLive() noexcept;
unsigned largeAllocsTotal() noexcept;
unsigned reclaimHitsTotal() noexcept;

// Scan ux0:/data once at startup so dozens of optional flag probes don't pay
// ~150 ms per failed FAT32 directory scan on real Vita hardware.
void preloadUx0DataIndex() noexcept;
// Returns false immediately when `path` is a direct child of ux0:/data/ that
// was absent during the startup scan; returns true otherwise so callers fall
// through to normal fopen/stat.
bool ux0DataMayExist(const char *path) noexcept;

} // namespace vita_mem

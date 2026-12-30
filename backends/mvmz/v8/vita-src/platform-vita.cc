// V8 platform layer for the PS Vita (vitasdk, newlib, pthreads).
//
// Memory: the Vita has no mmap. V8 uses:
//   - data: dynamic on-demand kernel USER_RW memblocks (4 MB standard chunks
//           plus dedicated blocks for >4 MB or >256 KB-aligned requests),
//           returning empty chunks to the Vita OS via sceKernelFreeMemBlock so
//           V8 shares the unified kernel_user pool with textures/PNGs/audio.
//           When the kernel has none left, small chunks from the game heap;
//   - code: the app's single executable window (sceKernelAllocMemBlockForVM).
// Code pages are RWX in V8's terms. A thread may write them only between
// SetJitWriteProtected(0) and SetJitWriteProtected(1), which map to
// sceKernelOpenVMDomain / sceKernelCloseVMDomain (closed only when no thread writes).

#include "code_write_lock.h"
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#include <vector>

#include "src/base/macros.h"
#include "src/base/platform/mutex.h"
#include "src/base/platform/platform-posix-time.h"
#include "src/base/platform/platform-posix.h"
#include "src/base/platform/platform.h"

// Sizes / hooks the embedder may override (define these symbols in the app).
extern "C" {
__attribute__((weak)) size_t v8_vita_data_bytes = 136u << 20;
__attribute__((weak)) size_t v8_vita_code_bytes = 16u << 20;
__attribute__((weak)) size_t v8_vita_reclaim_caches(size_t want_bytes);
// Pages from the game heap (newlib): 1 when the kernel has none left, 0 never,
// 2 before asking the kernel (to test them on a Vita with plenty of memory).
int v8_vita_heap_pages = 1;
}

namespace {

constexpr size_t kPage = 4096;

class Region {
 public:
  bool Init(uint8_t* base, size_t size) {
    base_ = base;
    pages_ = size / kPage;
    bits_.assign((pages_ + 31) / 32, 0);
    free_ = pages_;
    return base_ != nullptr;
  }
  bool Contains(const void* p) const {
    auto a = static_cast<const uint8_t*>(p);
    return base_ && a >= base_ && a < base_ + pages_ * kPage;
  }

  void* Alloc(size_t size, size_t alignment) {
    size_t n = (size + kPage - 1) / kPage;
    size_t align = alignment > kPage ? alignment / kPage : 1;
    // Align in address terms, not page-index terms.
    size_t base_off = (reinterpret_cast<uintptr_t>(base_) / kPage) % align;
    v8::base::MutexGuard guard(&mutex_);
    if (n > free_) return nullptr;
    size_t i = 0;
    while (i + n <= pages_) {
      size_t mis = (i + base_off) % align;
      if (mis) {
        i += align - mis;
        continue;
      }
      size_t j = 0;
      while (j < n && !Test(i + j)) j++;
      if (j == n) {
        for (size_t k = 0; k < n; k++) Set(i + k);
        free_ -= n;
        return base_ + i * kPage;
      }
      i += j + 1;  // skip past the used page
    }
    return nullptr;
  }
  void Free(void* p, size_t size) {
    size_t i = (static_cast<uint8_t*>(p) - base_) / kPage;
    size_t n = (size + kPage - 1) / kPage;
    v8::base::MutexGuard guard(&mutex_);
    for (size_t k = 0; k < n && i + k < pages_; k++) {
      if (Test(i + k)) {
        Clear(i + k);
        free_++;
      }
    }
  }
  size_t free_bytes() const { return free_ * kPage; }

 private:
  bool Test(size_t i) const { return bits_[i >> 5] & (1u << (i & 31)); }
  void Set(size_t i) { bits_[i >> 5] |= 1u << (i & 31); }
  void Clear(size_t i) { bits_[i >> 5] &= ~(1u << (i & 31)); }

  uint8_t* base_ = nullptr;
  size_t pages_ = 0, free_ = 0;
  std::vector<uint32_t> bits_;
  v8::base::Mutex mutex_;
};

class VitaDataPool {
 public:
  static constexpr size_t kStdUsable = 4u << 20;      // 4 MB usable per standard chunk
  static constexpr size_t kStdAlign = 256u << 10;     // 256 KB V8 page alignment
  static constexpr size_t kStdAlloc = kStdUsable + kStdAlign;
  static constexpr size_t kMaxChunks = 128;           // 32 of the kernel, 88 in the game heap
  static constexpr size_t kInlineBitWords = 128;      // covers up to 16 MB without malloc
  static constexpr size_t kKernelReserve = 12u << 20; // keep 12 MB free for Vita OS/stacks
  // Images may use memory down to 10 MB (vita_mem.h). A refused image is
  // recoverable, a refused V8 page ends the game: the last try goes lower.
  static constexpr size_t kLastTryReserve = 4u << 20;

  // The game heap's memory is not the kernel's: games stopped with 70 MB free
  // there. Small chunks, so that it gets them back soon.
  static constexpr size_t kHeapChunk = 1u << 20;

  struct Chunk {
    bool active = false;
    bool dedicated = false;
    bool in_heap = false;
    SceUID uid = -1;
    uint8_t* base = nullptr;
    size_t alloc_bytes = 0;
    size_t pages = 0;
    size_t free_pages = 0;
    uint32_t* bits = nullptr;
    uint32_t* heap_bits = nullptr;
    uint32_t inline_bits[kInlineBitWords];

    bool Contains(const void* p) const {
      auto a = static_cast<const uint8_t*>(p);
      return active && base && a >= base && a < base + pages * kPage;
    }
    bool Test(size_t i) const { return (bits[i >> 5] & (1u << (i & 31))) != 0; }
    void Set(size_t i) { bits[i >> 5] |= (1u << (i & 31)); }
    void Clear(size_t i) { bits[i >> 5] &= ~(1u << (i & 31)); }

    void Init(SceUID u, uint8_t* b, size_t alloc_b, size_t usable_b, bool ded, bool heap = false) {
      active = true;
      in_heap = heap;
      dedicated = ded;
      uid = u;
      base = b;
      alloc_bytes = alloc_b;
      pages = usable_b / kPage;
      free_pages = pages;
      const size_t words = (pages + 31) / 32;
      if (words <= kInlineBitWords) {
        heap_bits = nullptr;
        bits = inline_bits;
        memset(inline_bits, 0, words * sizeof(uint32_t));
      } else {
        heap_bits = static_cast<uint32_t*>(calloc(words, sizeof(uint32_t)));
        bits = heap_bits;
      }
    }

    void* AllocLocked(size_t size, size_t alignment) {
      if (!active || !bits) return nullptr;
      const size_t n = (size + kPage - 1) / kPage;
      if (n == 0 || n > free_pages) return nullptr;
      const size_t align = alignment > kPage ? alignment / kPage : 1;
      const size_t base_off = (reinterpret_cast<uintptr_t>(base) / kPage) % align;
      size_t i = 0;
      while (i + n <= pages) {
        const size_t mis = (i + base_off) % align;
        if (mis) {
          i += align - mis;
          continue;
        }
        size_t j = 0;
        while (j < n && !Test(i + j)) ++j;
        if (j == n) {
          for (size_t k = 0; k < n; ++k) Set(i + k);
          free_pages -= n;
          return base + i * kPage;
        }
        i += j + 1;
      }
      return nullptr;
    }

    void FreeLocked(void* p, size_t size) {
      const size_t i = (static_cast<uint8_t*>(p) - base) / kPage;
      const size_t n = (size + kPage - 1) / kPage;
      for (size_t k = 0; k < n && i + k < pages; ++k) {
        if (Test(i + k)) {
          Clear(i + k);
          ++free_pages;
        }
      }
    }
  };

  void* Alloc(size_t size, size_t alignment) {
    if (size == 0) return nullptr;
    const size_t align_bytes = alignment > kPage ? alignment : kPage;
    const bool use_std = (size <= kStdUsable && align_bytes <= kStdAlign);

    Lock();
    // Those in the game heap last, so that they empty.
    for (int heap = 0; use_std && heap < (heap_chunks_ ? 2 : 1); ++heap) {
      for (size_t idx = 0; idx < kMaxChunks; ++idx) {
        Chunk& c = chunks_[idx];
        if (!c.active || c.dedicated || c.in_heap != (heap != 0)) continue;
        if (void* p = c.AllocLocked(size, align_bytes)) {
          Unlock();
          return p;
        }
      }
    }
    size_t alloc_bytes = 0;
    if (use_std) {
      alloc_bytes = kStdAlloc;
    } else {
      const size_t pad = align_bytes > kPage ? (align_bytes - kPage) : 0;
      alloc_bytes = ((size + pad + kPage - 1) / kPage) * kPage;
    }
    const bool has_slot = FindFreeSlotLocked() < kMaxChunks;
    const size_t cap = v8_vita_data_bytes;
    const bool under_cap = (live_bytes_ + alloc_bytes <= cap) ||
                           (live_bytes_ == 0 && alloc_bytes <= cap + kStdAlign);
    Unlock();

    if (!has_slot || !under_cap) return nullptr;

    if (v8_vita_heap_pages == 2) {
      if (void* p = AllocInGameHeap(size, align_bytes, use_std)) return p;
    }

    // Allocate a new kernel USER_RW block outside the pool lock.
    auto tryKernelAlloc = [&](size_t reserve) -> SceUID {
      if (KernelFreeBytes() < alloc_bytes + reserve) return -1;
      return sceKernelAllocMemBlock("v8data", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
                                    static_cast<SceSize>(alloc_bytes), nullptr);
    };
    SceUID uid = tryKernelAlloc(kKernelReserve);
    if (uid < 0 && v8_vita_reclaim_caches) {
      // Ask for all that is missing, reserve included, not just this block.
      const size_t need = alloc_bytes + kKernelReserve, have = KernelFreeBytes();
      v8_vita_reclaim_caches(need > have ? need - have : alloc_bytes);
      uid = tryKernelAlloc(kKernelReserve);
    }
    if (uid < 0) uid = tryKernelAlloc(kLastTryReserve);
    if (uid < 0) return AllocInGameHeap(size, align_bytes, use_std);

    void* raw = nullptr;
    if (sceKernelGetMemBlockBase(uid, &raw) < 0 || !raw) {
      sceKernelFreeMemBlock(uid);
      return nullptr;
    }
    const uintptr_t raw_addr = reinterpret_cast<uintptr_t>(raw);
    const size_t target_align = use_std ? kStdAlign : align_bytes;
    const uintptr_t usable_addr =
        (raw_addr + target_align - 1u) & ~(target_align - 1u);
    const size_t usable_bytes =
        use_std ? ((raw_addr + alloc_bytes) - usable_addr)
                : (((size + kPage - 1) / kPage) * kPage);

    Lock();
    const size_t slot = FindFreeSlotLocked();
    if (slot >= kMaxChunks) {
      Unlock();
      sceKernelFreeMemBlock(uid);
      return nullptr;
    }
    Chunk& c = chunks_[slot];
    c.Init(uid, reinterpret_cast<uint8_t*>(usable_addr), alloc_bytes,
           usable_bytes, !use_std);
    void* p = c.AllocLocked(size, align_bytes);
    if (!p) {
      uint32_t* hb = c.heap_bits;
      c.active = false;
      c.uid = -1;
      c.base = nullptr;
      c.bits = nullptr;
      c.heap_bits = nullptr;
      Unlock();
      sceKernelFreeMemBlock(uid);
      free(hb);
      return nullptr;
    }
    live_bytes_ += alloc_bytes;
    ++live_chunks_;
    Unlock();
    return p;
  }

  void* AllocInGameHeap(size_t size, size_t align_bytes, bool use_std) {
    if (!v8_vita_heap_pages) return nullptr;
    const size_t align = use_std ? kStdAlign : align_bytes;
    const size_t exact = ((size + kPage - 1) / kPage) * kPage;
    size_t bytes = use_std && exact < kHeapChunk ? kHeapChunk : exact;
    void* raw = memalign(align, bytes);
    if (!raw && bytes > exact) raw = memalign(align, bytes = exact);
    if (!raw) return nullptr;
    void* p = nullptr;
    Lock();
    const size_t slot = FindFreeSlotLocked();
    if (slot < kMaxChunks) {
      Chunk& c = chunks_[slot];
      c.Init(-1, static_cast<uint8_t*>(raw), bytes, bytes, !use_std, true);
      p = c.AllocLocked(size, align_bytes);
      if (p) {
        live_bytes_ += bytes;
        heap_bytes_ += bytes;
        ++live_chunks_;
        ++heap_chunks_;
      } else {
        free(c.heap_bits);
        c.active = false;
        c.bits = c.heap_bits = nullptr;
        c.base = nullptr;
      }
    }
    Unlock();
    if (!p) FreeGameHeap(raw);
    return p;
  }

  void Free(void* p, size_t size) {
    if (!p) return;
    SceUID free_uid = -1;
    void* free_heap = nullptr;
    uint32_t* free_bits = nullptr;

    Lock();
    for (size_t idx = 0; idx < kMaxChunks; ++idx) {
      Chunk& c = chunks_[idx];
      if (!c.Contains(p)) continue;
      c.FreeLocked(p, size);
      if (c.free_pages == c.pages) {
        bool release = c.dedicated || c.in_heap;
        if (!release) {
          // Keep at most 1 empty standard chunk warm to avoid GC alloc churn.
          for (size_t j = 0; j < kMaxChunks; ++j) {
            if (j != idx && chunks_[j].active && !chunks_[j].dedicated && !chunks_[j].in_heap &&
                chunks_[j].free_pages == chunks_[j].pages) {
              release = true;
              break;
            }
          }
        }
        if (release) {
          free_uid = c.uid;
          if (c.in_heap) free_heap = ForgetHeapLocked(c);
          free_bits = c.heap_bits;
          live_bytes_ -= c.alloc_bytes;
          --live_chunks_;
          c.active = false;
          c.dedicated = false;
          c.uid = -1;
          c.base = nullptr;
          c.alloc_bytes = 0;
          c.pages = 0;
          c.free_pages = 0;
          c.bits = nullptr;
          c.heap_bits = nullptr;
        }
      }
      break;
    }
    Unlock();

    if (free_uid >= 0) sceKernelFreeMemBlock(free_uid);
    if (free_heap) FreeGameHeap(free_heap);
    if (free_bits) free(free_bits);
  }

  size_t TrimIdle(size_t want_bytes) {
    if (!TryLock()) return 0;
    SceUID uids[kMaxChunks];
    uint32_t* hbits[kMaxChunks];
    void* heap[kMaxChunks];
    size_t count = 0;
    size_t freed = 0;
    for (size_t idx = 0; idx < kMaxChunks; ++idx) {
      Chunk& c = chunks_[idx];
      if (!c.active || c.free_pages != c.pages) continue;
      uids[count] = c.uid;
      hbits[count] = c.heap_bits;
      heap[count] = c.in_heap ? ForgetHeapLocked(c) : nullptr;
      ++count;
      freed += c.alloc_bytes;
      live_bytes_ -= c.alloc_bytes;
      --live_chunks_;
      c.active = false;
      c.dedicated = false;
      c.uid = -1;
      c.base = nullptr;
      c.alloc_bytes = 0;
      c.pages = 0;
      c.free_pages = 0;
      c.bits = nullptr;
      c.heap_bits = nullptr;
      if (want_bytes > 0 && freed >= want_bytes) break;
    }
    Unlock();

    for (size_t i = 0; i < count; ++i) {
      if (uids[i] >= 0) sceKernelFreeMemBlock(uids[i]);
      if (heap[i]) FreeGameHeap(heap[i]);
      if (hbits[i]) free(hbits[i]);
    }
    return freed;
  }

  size_t live_bytes() {
    Lock();
    const size_t v = live_bytes_;
    Unlock();
    return v;
  }
  size_t heap_bytes() {
    Lock();
    const size_t v = heap_bytes_;
    Unlock();
    return v;
  }
  unsigned chunk_count() {
    Lock();
    const unsigned v = live_chunks_;
    Unlock();
    return v;
  }
  size_t free_bytes() {
    Lock();
    size_t in_chunks = 0;
    for (size_t i = 0; i < kMaxChunks; ++i) {
      if (chunks_[i].active) in_chunks += chunks_[i].free_pages * kPage;
    }
    const size_t cap = v8_vita_data_bytes;
    const size_t cap_rem = cap > live_bytes_ ? (cap - live_bytes_) : 0;
    Unlock();
    const size_t kfree = KernelFreeBytes();
    const size_t khead = kfree > kKernelReserve ? (kfree - kKernelReserve) : 0;
    return in_chunks + (cap_rem < khead ? cap_rem : khead);
  }

 private:
  static void FreeGameHeap(void* p) { free(p); }
  // The caller clears the rest of the chunk and frees the memory unlocked.
  void* ForgetHeapLocked(Chunk& c) {
    heap_bytes_ -= c.alloc_bytes;
    --heap_chunks_;
    c.in_heap = false;
    return c.base;
  }
  static size_t KernelFreeBytes() {
    SceKernelFreeMemorySizeInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetFreeMemorySize(&info) < 0) return 0;
    return static_cast<size_t>(info.size_user);
  }
  size_t FindFreeSlotLocked() const {
    for (size_t i = 0; i < kMaxChunks; ++i) {
      if (!chunks_[i].active) return i;
    }
    return kMaxChunks;
  }
  bool TryLock() {
    return __atomic_exchange_n(&lock_, 1u, __ATOMIC_ACQUIRE) == 0u;
  }
  void Lock() {
    int spin = 0;
    while (__atomic_exchange_n(&lock_, 1u, __ATOMIC_ACQUIRE) != 0u) {
      if (spin < 64) {
        ++spin;
        __asm__ volatile("yield" ::: "memory");
      } else {
        sceKernelDelayThread(50);
      }
    }
  }
  void Unlock() { __atomic_store_n(&lock_, 0u, __ATOMIC_RELEASE); }

  uint32_t lock_ = 0;
  size_t live_bytes_ = 0, heap_bytes_ = 0;  // heap_*: of these in the game heap
  unsigned live_chunks_ = 0, heap_chunks_ = 0;
  Chunk chunks_[kMaxChunks];
};

VitaDataPool g_data_pool;
Region* g_code;
SceUID g_code_uid = -1;

// Per-thread hardware thread pointer (1-cycle ARM CP15 read, zero syscalls).
static inline uintptr_t readTpidruro() {
  uintptr_t tp;
  __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(tp));
  return tp;
}

int g_domain_opens_impl = 0;

void InitRegions();

// See code_write_lock.h for the rule about waiting. Uses TPIDRURO directly
// (no thread_local) to avoid any recursion with emutls.
struct VmDomainPlatform {
  static uintptr_t ThreadId() { return readTpidruro(); }
  static void Yield() { __asm__ volatile("yield" ::: "memory"); }
  static void Sleep() { sceKernelDelayThread(50); }
  static void Open() {
    int r = sceKernelOpenVMDomain();
    if (r < 0) {
      char m[80];
      snprintf(m, sizeof(m), "v8-vita: OpenVMDomain failed 0x%08x\n",
               static_cast<unsigned>(r));
      SceUID fd = sceIoOpen("ux0:/data/v8vita/out.txt",
                            SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
      if (fd >= 0) {
        sceIoWrite(fd, m, strlen(m));
        sceIoClose(fd);
      }
    }
    __atomic_add_fetch(&g_domain_opens_impl, 1, __ATOMIC_RELAXED);
  }
  static void Close() { sceKernelCloseVMDomain(); }
};
CodeWriteLock<VmDomainPlatform> g_codeWrite;

void VitaEnterCodeWrite() {
  // Opening before the VM block exists silently does nothing.
  InitRegions();
  g_codeWrite.Enter();
}

void VitaLeaveCodeWrite() { g_codeWrite.Leave(); }

// Errors go to the app's log file: stderr is not visible on the Vita.
void VitaLog(const char* msg) {
  SceUID fd = sceIoOpen("ux0:/data/v8vita/out.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
  if (fd >= 0) {
    sceIoWrite(fd, msg, strlen(msg));
    sceIoClose(fd);
  }
}

void InitRegionsOnce();
void InitRegions() {
  static pthread_once_t once = PTHREAD_ONCE_INIT;
  pthread_once(&once, InitRegionsOnce);
}

void InitRegionsOnce() {
  g_code = new Region();
  g_code_uid = sceKernelAllocMemBlockForVM("v8code", v8_vita_code_bytes);
  if (g_code_uid < 0) {
    char m[96];
    snprintf(m, sizeof(m), "v8-vita: code window of %u bytes failed 0x%08x\n",
             static_cast<unsigned>(v8_vita_code_bytes), static_cast<unsigned>(g_code_uid));
    VitaLog(m);
    abort();
  }
  void* code = nullptr;
  sceKernelGetMemBlockBase(g_code_uid, &code);
  g_code->Init(static_cast<uint8_t*>(code), v8_vita_code_bytes);
}

// Zero memory in either region; code pages need the write window.
uint64_t g_zero_bytes = 0, g_zero_us = 0;
void ZeroPagesImpl(void* address, size_t size);
void ZeroPages(void* address, size_t size) {
  SceUInt64 t = sceKernelGetProcessTimeWide();
  ZeroPagesImpl(address, size);
  g_zero_us += sceKernelGetProcessTimeWide() - t;
  g_zero_bytes += size;
}
void ZeroPagesImpl(void* address, size_t size) {
  if (g_code->Contains(address)) {
    VitaEnterCodeWrite();
    memset(address, 0, size);
    VitaLeaveCodeWrite();
    sceKernelSyncVMDomain(g_code_uid, address, size);
  } else {
    memset(address, 0, size);
  }
}

bool IsJitPermission(v8::base::OS::MemoryPermission access) {
  using P = v8::base::OS::MemoryPermission;
  return access == P::kNoAccessWillJitLater || access == P::kReadWriteExecute ||
         access == P::kReadExecute;
}

class VitaMemoryMappedFile final : public v8::base::OS::MemoryMappedFile {
 public:
  VitaMemoryMappedFile(void* memory, size_t size)
      : memory_(memory), size_(size) {}
  ~VitaMemoryMappedFile() final { free(memory_); }
  void* memory() const final { return memory_; }
  size_t size() const final { return size_; }

 private:
  void* memory_;
  size_t size_;
};

}  // namespace

extern "C" void v8_vita_flush_code(void* start, size_t size) {
  if (g_code && g_code->Contains(start))
    sceKernelSyncVMDomain(g_code_uid, start, size);
}

// For vita_v8_sync_wrap.cpp: give up write access before sleeping, take it back
// afterwards with the depth that pause returned (0: this thread had none).
extern "C" int v8_vita_code_write_pause() { return g_codeWrite.Pause(); }
extern "C" void v8_vita_code_write_resume(int depth) { g_codeWrite.Resume(depth); }

extern "C" size_t v8_vita_code_free_bytes() { return g_code ? g_code->free_bytes() : 0; }
extern "C" int v8_vita_domain_opens();
extern "C" size_t v8_vita_data_free_bytes() { return g_data_pool.free_bytes(); }
extern "C" size_t v8_vita_data_live_bytes() { return g_data_pool.live_bytes(); }
extern "C" size_t v8_vita_data_heap_bytes() { return g_data_pool.heap_bytes(); }
extern "C" unsigned v8_vita_data_chunk_count() { return g_data_pool.chunk_count(); }
extern "C" size_t v8_vita_trim_idle_chunks(size_t want_bytes) {
  return g_data_pool.TrimIdle(want_bytes);
}

namespace v8 {
namespace base {

int v8_vita_thread_id() { return sceKernelGetThreadId(); }

// Write access to the code window (an ARM MMU domain) is process-wide exclusive
// on Vita: only one thread may hold sceKernelOpenVMDomain() at a time. V8
// brackets every code-page write with RwxMemoryWriteScope -> SetJitWriteProtected(0/1),
// so toggling under g_codeWrite safely supports concurrent compilation and GC.
void SetJitWriteProtected(int enable) {
  if (!enable) {
    VitaEnterCodeWrite();
  } else {
    VitaLeaveCodeWrite();
  }
}

// --- memory ---------------------------------------------------------------

// static
void* OS::Allocate(void* hint, size_t size, size_t alignment,
                   MemoryPermission access) {
  InitRegions();
  void* p = IsJitPermission(access) ? g_code->Alloc(size, alignment)
                                    : g_data_pool.Alloc(size, alignment);
  if (p) ZeroPages(p, size);
  return p;
}

// static
void* OS::AllocateShared(size_t size, MemoryPermission access) { return nullptr; }

// static
void* OS::AllocateShared(void* hint, size_t size, MemoryPermission access,
                         PlatformSharedMemoryHandle handle, uint64_t offset) {
  return nullptr;
}

// static
void OS::Free(void* address, size_t size) {
  if (!address) return;
  if (g_code && g_code->Contains(address)) {
    g_code->Free(address, size);
  } else {
    g_data_pool.Free(address, size);
  }
}

// static
void OS::FreeShared(void* address, size_t size) {}

// static
void OS::Release(void* address, size_t size) { Free(address, size); }

// static
bool OS::SetPermissions(void* address, size_t size, MemoryPermission access) {
  return true;
}

// static
void OS::SetDataReadOnly(void* address, size_t size) {}

// static
bool OS::RecommitPages(void* address, size_t size, MemoryPermission access) {
  return true;
}

// static
bool OS::DiscardSystemPages(void* address, size_t size) { return true; }

// static
bool OS::DecommitPages(void* address, size_t size) {
  // Decommitted pages must read as zero when used again.
  ZeroPages(address, size);
  return true;
}

// static
bool OS::CanReserveAddressSpace() { return true; }

// static
Optional<AddressSpaceReservation> OS::CreateAddressSpaceReservation(
    void* hint, size_t size, size_t alignment,
    MemoryPermission max_permission) {
  MemoryPermission permission =
      max_permission == MemoryPermission::kReadWriteExecute
          ? MemoryPermission::kNoAccessWillJitLater
          : MemoryPermission::kNoAccess;
  void* reservation = Allocate(hint, size, alignment, permission);
  if (!reservation) return {};
  return AddressSpaceReservation(reservation, size);
}

// static
void OS::FreeAddressSpaceReservation(AddressSpaceReservation reservation) {
  Free(reservation.base(), reservation.size());
}

// static
PlatformSharedMemoryHandle OS::CreateSharedMemoryHandleForTesting(size_t size) {
  return kInvalidSharedMemoryHandle;
}

// static
void OS::DestroySharedMemoryHandle(PlatformSharedMemoryHandle handle) {}

// static
bool OS::HasLazyCommits() { return false; }

// Pages inside a reservation are already backed; only zeroing matters.
Optional<AddressSpaceReservation> AddressSpaceReservation::CreateSubReservation(
    void* address, size_t size, OS::MemoryPermission max_permission) {
  return AddressSpaceReservation(address, size);
}
bool AddressSpaceReservation::FreeSubReservation(
    AddressSpaceReservation reservation) {
  return true;
}
bool AddressSpaceReservation::Allocate(void* address, size_t size,
                                       OS::MemoryPermission access) {
  return true;
}
bool AddressSpaceReservation::Free(void* address, size_t size) {
  return OS::DecommitPages(address, size);
}
bool AddressSpaceReservation::AllocateShared(void* address, size_t size,
                                             OS::MemoryPermission access,
                                             PlatformSharedMemoryHandle handle,
                                             uint64_t offset) {
  return false;
}
bool AddressSpaceReservation::FreeShared(void* address, size_t size) {
  return false;
}
bool AddressSpaceReservation::SetPermissions(void* address, size_t size,
                                             OS::MemoryPermission access) {
  return true;
}
bool AddressSpaceReservation::RecommitPages(void* address, size_t size,
                                            OS::MemoryPermission access) {
  return true;
}
bool AddressSpaceReservation::DiscardSystemPages(void* address, size_t size) {
  return true;
}
bool AddressSpaceReservation::DecommitPages(void* address, size_t size) {
  return OS::DecommitPages(address, size);
}

// --- files ------------------------------------------------------------------

// static
OS::MemoryMappedFile* OS::MemoryMappedFile::open(const char* name,
                                                 FileMode mode) {
  FILE* f = fopen(name, "rb");
  if (!f) return nullptr;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  void* mem = size > 0 ? malloc(size) : nullptr;
  if (size > 0 &&
      (!mem || fread(mem, 1, size, f) != static_cast<size_t>(size))) {
    free(mem);
    fclose(f);
    return nullptr;
  }
  fclose(f);
  return new VitaMemoryMappedFile(mem, size);
}

// static
OS::MemoryMappedFile* OS::MemoryMappedFile::create(const char* name,
                                                   size_t size, void* initial) {
  FILE* f = fopen(name, "wb");
  if (!f) return nullptr;
  if (size) fwrite(initial, 1, size, f);
  fclose(f);
  void* mem = malloc(size ? size : 1);
  if (size) memcpy(mem, initial, size);
  return new VitaMemoryMappedFile(mem, size);
}

// --- what platform-linux.cc provides on Linux ------------------------------

TimezoneCache* OS::CreateTimezoneCache() {
  return new PosixDefaultTimezoneCache();
}

void OS::SignalCodeMovingGC() {}

void OS::AdjustSchedulingParams() {}

void* OS::RemapShared(void* old_address, void* new_address, size_t size) {
  return nullptr;
}

std::vector<OS::MemoryRange> OS::GetFreeMemoryRangesWithin(
    Address boundary_start, Address boundary_end, size_t minimum_size,
    size_t alignment) {
  return {};
}

std::vector<OS::SharedLibraryAddress> OS::GetSharedLibraryAddresses() {
  return {};
}

bool OS::RemapPages(const void* address, size_t size, void* new_address,
                    MemoryPermission access) {
  return false;
}

int OS::GetUserTime(uint32_t* secs, uint32_t* usecs) {
  SceUInt64 t = sceKernelGetProcessTimeWide();
  *secs = static_cast<uint32_t>(t / 1000000);
  *usecs = static_cast<uint32_t>(t % 1000000);
  return 0;
}

// static
Stack::StackSlot Stack::ObtainCurrentThreadStackStart() {
  SceKernelThreadInfo info;
  memset(&info, 0, sizeof(info));
  info.size = sizeof(info);
  if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) < 0) return nullptr;
  return static_cast<uint8_t*>(info.stack) + info.stackSize;
}

// The Vita build uses the hard-float ABI.
bool OS::ArmUsingHardFloat() { return true; }

}  // namespace base
}  // namespace v8

// newlib on the Vita has memalign but no posix_memalign.
extern "C" int posix_memalign(void** p, size_t align, size_t n) {
  void* r = memalign(align < sizeof(void*) ? sizeof(void*) : align, n ? n : 1);
  if (!r) return ENOMEM;
  *p = r;
  return 0;
}

// zlib's CPU probe is compiled out without an OS define; nothing to detect.
extern "C" void Cr_z_cpu_check_features(void) {}

extern "C" int v8_vita_domain_opens() {
  return __atomic_load_n(&g_domain_opens_impl, __ATOMIC_RELAXED);
}

extern "C" void v8_vita_zero_stats(uint64_t* bytes, uint64_t* us) {
  *bytes = g_zero_bytes;
  *us = g_zero_us;
}

// Fast lock-free TPIDRURO-indexed emutls implementation.
// Replaces libgcc's pthread_getspecific -> kernel lookup (~486 ns/call on Vita)
// with a 1-instruction ARM CP15 TPIDRURO read + direct table load (~10 ns).
namespace {

struct GccEmutlsObject {
  size_t size;
  size_t align;
  union {
    uintptr_t offset;
    void* ptr;
  } loc;
  void* templ;
};

constexpr size_t kEmutlsMaxVars = 256;
constexpr size_t kEmutlsMaxThreads = 64;
constexpr uintptr_t kEmutlsTombstone = 1u;

struct EmutlsThreadSlot {
  uintptr_t tp;
  void** slots;
};

static EmutlsThreadSlot g_emutlsTable[kEmutlsMaxThreads];
static uint32_t g_emutlsLock = 0;
static uintptr_t g_emutlsNextVar = 0;
static pthread_key_t g_emutlsCleanupKey;
static pthread_once_t g_emutlsKeyOnce = PTHREAD_ONCE_INIT;

// The Vita runs the highest-priority ready thread only. A waiter that never
// sleeps would keep a lower-priority holder on the same core from finishing.
static inline void emutlsLock() {
  unsigned spins = 0;
  while (__atomic_exchange_n(&g_emutlsLock, 1u, __ATOMIC_ACQUIRE) != 0u) {
    if (++spins < 64) {
      __asm__ volatile("yield" ::: "memory");
    } else {
      sceKernelDelayThread(50);
    }
  }
}

static inline void emutlsUnlock() {
  __atomic_store_n(&g_emutlsLock, 0u, __ATOMIC_RELEASE);
}

static void emutlsThreadDtor(void* arg) {
  const uintptr_t idx = reinterpret_cast<uintptr_t>(arg) - 1u;
  if (idx >= kEmutlsMaxThreads) return;
  emutlsLock();
  void** slots = g_emutlsTable[idx].slots;
  g_emutlsTable[idx].slots = nullptr;
  __atomic_store_n(&g_emutlsTable[idx].tp, kEmutlsTombstone, __ATOMIC_RELEASE);
  emutlsUnlock();
  if (slots) {
    for (size_t i = 1; i < kEmutlsMaxVars; ++i) {
      if (slots[i]) free(slots[i]);
    }
    free(slots);
  }
}

static void emutlsInitKeyOnce() {
  pthread_key_create(&g_emutlsCleanupKey, emutlsThreadDtor);
}

static void* emutlsAllocVar(void** slots, uintptr_t offset, GccEmutlsObject* obj) {
  const size_t sz = obj->size ? obj->size : 1u;
  const size_t al = obj->align > sizeof(void*) ? obj->align : sizeof(void*);
  void* mem = (al <= sizeof(void*)) ? malloc(sz) : memalign(al, sz);
  if (!mem) abort();
  if (obj->templ) {
    memcpy(mem, obj->templ, obj->size);
  } else {
    memset(mem, 0, sz);
  }
  slots[offset] = mem;
  return mem;
}

static void** emutlsRegisterThread(uintptr_t tp) {
  pthread_once(&g_emutlsKeyOnce, emutlsInitKeyOnce);
  void** slots = static_cast<void**>(calloc(kEmutlsMaxVars, sizeof(void*)));
  if (!slots) abort();

  emutlsLock();
  const uint32_t h = (static_cast<uint32_t>(tp >> 5) ^ static_cast<uint32_t>(tp >> 13)) &
                     (kEmutlsMaxThreads - 1u);
  size_t chosen = kEmutlsMaxThreads;
  for (size_t step = 0; step < kEmutlsMaxThreads; ++step) {
    const size_t idx = (h + step) & (kEmutlsMaxThreads - 1u);
    const uintptr_t cur = g_emutlsTable[idx].tp;
    if (cur == tp && g_emutlsTable[idx].slots) {
      void** existing = g_emutlsTable[idx].slots;
      emutlsUnlock();
      free(slots);
      return existing;
    }
    if ((cur == 0u || cur == kEmutlsTombstone) && chosen == kEmutlsMaxThreads) {
      chosen = idx;
      if (cur == 0u) break;
    }
  }
  if (chosen == kEmutlsMaxThreads) {
    emutlsUnlock();
    abort();
  }
  g_emutlsTable[chosen].slots = slots;
  __atomic_store_n(&g_emutlsTable[chosen].tp, tp, __ATOMIC_RELEASE);
  emutlsUnlock();

  // Register cleanup once per thread (cold path only).
  pthread_setspecific(g_emutlsCleanupKey, reinterpret_cast<void*>(chosen + 1u));
  return slots;
}

static uintptr_t emutlsAssignOffset(GccEmutlsObject* obj) {
  emutlsLock();
  uintptr_t off = __atomic_load_n(&obj->loc.offset, __ATOMIC_RELAXED);
  if (off == 0u) {
    off = ++g_emutlsNextVar;
    if (off >= kEmutlsMaxVars) {
      emutlsUnlock();
      abort();
    }
    __atomic_store_n(&obj->loc.offset, off, __ATOMIC_RELEASE);
  }
  emutlsUnlock();
  return off;
}

}  // namespace

static volatile unsigned g_emutls_calls = 0;
extern "C" void* __real___emutls_get_address(void* obj);
extern "C" void* __wrap___emutls_get_address(void* vobj) {
  auto* obj = static_cast<GccEmutlsObject*>(vobj);
  uintptr_t offset = __atomic_load_n(&obj->loc.offset, __ATOMIC_ACQUIRE);
  if (__builtin_expect(offset == 0u, 0)) {
    offset = emutlsAssignOffset(obj);
  }
  const uintptr_t tp = readTpidruro();
  const uint32_t h = (static_cast<uint32_t>(tp >> 5) ^ static_cast<uint32_t>(tp >> 13)) &
                     (kEmutlsMaxThreads - 1u);
  void** slots = nullptr;
  for (size_t step = 0; step < kEmutlsMaxThreads; ++step) {
    const size_t idx = (h + step) & (kEmutlsMaxThreads - 1u);
    const uintptr_t cur = __atomic_load_n(&g_emutlsTable[idx].tp, __ATOMIC_ACQUIRE);
    if (__builtin_expect(cur == tp, 1)) {
      slots = g_emutlsTable[idx].slots;
      break;
    }
    if (cur == 0u) break;
  }
  if (__builtin_expect(!slots, 0)) {
    slots = emutlsRegisterThread(tp);
  }
  void* ptr = slots[offset];
  if (__builtin_expect(ptr != nullptr, 1)) return ptr;
  return emutlsAllocVar(slots, offset, obj);
}
extern "C" unsigned v8_vita_emutls_calls() { return g_emutls_calls; }

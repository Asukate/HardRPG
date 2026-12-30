// Write access to V8's code window on the Vita. sceKernelOpenVMDomain() has
// one owner per process, so "may write code" is a process-wide exclusive lock
// with a nesting depth, taken inside V8 wherever desktop systems only change
// the calling thread's own rights. V8's lock order does not know about it.
//
// Rule that keeps it free of deadlocks: a thread never sleeps for another
// thread while it owns this lock. Waiting code calls pause() before its first
// sleep and resume() once it has what it waited for (vita_v8_sync_wrap.cpp).
// Without it: the game thread, writing new code, started a GC and waited for
// the safepoint mutex; a compiler thread owned that mutex (~LocalHeap) and
// waited here. The game froze for good (Demons Roots, 2026-12-23).
//
// The platform (thread id, sleeping, opening the window) is a parameter, so
// runtime/tests/test_code_write_lock.cpp can run this on a PC.
#pragma once
#include <stdint.h>

template <class Platform>
class CodeWriteLock {
 public:
  void Enter() {
    const uintptr_t me = Platform::ThreadId();
    if (Owns(me)) {
      ++depth_;
      return;
    }
    Acquire(me, 1);
  }
  void Leave() {
    if (!Owns(Platform::ThreadId())) return;
    if (--depth_ > 0) return;
    Release();
  }
  // Gives the lock up if this thread owns it. Returns the depth for Resume.
  int Pause() {
    if (!Owns(Platform::ThreadId())) return 0;
    const int depth = depth_;
    depth_ = 0;
    Release();
    return depth;
  }
  void Resume(int depth) {
    if (depth > 0) Acquire(Platform::ThreadId(), depth);
  }

 private:
  bool Owns(uintptr_t me) const {
    return __atomic_load_n(&owner_, __ATOMIC_RELAXED) == me;
  }
  void Acquire(uintptr_t me, int depth) {
    int spin = 0;
    while (__atomic_exchange_n(&lock_, 1u, __ATOMIC_ACQUIRE) != 0u) {
      if (spin < 64) {
        ++spin;
        Platform::Yield();
      } else {
        Platform::Sleep();
      }
    }
    Platform::Open();
    depth_ = depth;
    __atomic_store_n(&owner_, me, __ATOMIC_RELAXED);
  }
  void Release() {
    Platform::Close();
    __atomic_store_n(&owner_, static_cast<uintptr_t>(0), __ATOMIC_RELAXED);
    __atomic_store_n(&lock_, 0u, __ATOMIC_RELEASE);
  }

  uint32_t lock_ = 0;
  uintptr_t owner_ = 0;
  int depth_ = 0;
};

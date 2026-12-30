#pragma once
// For the short locks that the game's thread shares with the threads that load
// and decode (165-180). Vita mutexes do not pass a waiter's priority on: a loader
// that lost its core to V8's compilers or a picture decoder while it held the
// list of finished sounds stopped the game for 0.58 s (Fear & Hunger 2). A
// loader goes above them just before it takes the lock, and back after it.
// Each thread changes only its own priority: changing another one's does not
// always work. Off: ux0:/data/runtime_plain_loader_locks.flag
#ifdef VITA
#include <psp2/kernel/threadmgr.h>

namespace vita_hurry {
constexpr int kPriority = 145;   // above drawing (150), below playing sound (120-140)
inline bool g_off = false;       // set before other threads start

inline int begin() {             // 0: nothing to undo
    if (g_off) return 0;
    const int own = sceKernelGetThreadCurrentPriority();
    if (own < 165 || own > 191) return 0;
    return sceKernelChangeThreadPriority(0, kPriority) >= 0 ? own : 0;
}
inline void end(int own) { if (own) sceKernelChangeThreadPriority(0, own); }

struct Scope {                   // declare it before the lock's guard
    const int own = begin();
    Scope() = default;
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;
    ~Scope() { end(own); }
};
} // namespace vita_hurry
#else
namespace vita_hurry { struct Scope { Scope() {} ~Scope() {} }; }
#endif

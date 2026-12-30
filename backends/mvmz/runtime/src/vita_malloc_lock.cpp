// newlib's malloc lock, with the holder raised while the game's thread waits.
//
// The threads that read files and decode pictures and sounds rank below V8's
// helpers. When one of them loses its core inside malloc, the game's thread,
// which allocates all the time, stands still until a core is free. Vita
// mutexes do not pass the waiter's priority on, so that is done in
// malloc_lock.h, with atomic owner tracking (no lock-handoff gap) and
// game-first wakeup.
//
// Off switches:
//   ux0:/data/runtime_old_malloc_lock.flag   -> previous LwMutex wrapper
//   ux0:/data/runtime_plain_malloc_lock.flag -> no raising (plain lock)
#ifdef VITA
#include "vita_malloc_lock.h"
#include "malloc_lock.h"

#include <atomic>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

struct _reent;

namespace {

SceUID g_gameSema = -1;
SceUID g_otherSema = -1;

struct VitaOps {
    static int threadId() { return sceKernelGetThreadId(); }
    static uint64_t nowUs() { return sceKernelGetProcessTimeWide(); }
    static int getPriority(int tid) {
        SceKernelThreadInfo info{};
        info.size = sizeof info;
        return sceKernelGetThreadInfo(tid, &info) >= 0 ? info.currentPriority : -1;
    }
    static int setPriority(int tid, int prio) {
        return sceKernelChangeThreadPriority(tid, prio);
    }
    static void waitGame(unsigned us) {
        unsigned int t = us;
        sceKernelWaitSema(g_gameSema, 1, &t);
    }
    static void signalGame() { sceKernelSignalSema(g_gameSema, 1); }
    static void waitOther(unsigned us) {
        unsigned int t = us;
        sceKernelWaitSema(g_otherSema, 1, &t);
    }
    static void signalOther() { sceKernelSignalSema(g_otherSema, 1); }
};

// Constant-initialized (zero dynamic ctor): _init_vita_malloc runs before
// C++ static constructors.
malloc_lock::Lock<VitaOps> g_lock;
bool g_useOld = false;

// Previous LwMutex implementation (kept for ux0:/data/runtime_old_malloc_lock.flag).
SceKernelLwMutexWork g_oldMutex;
std::atomic<int> g_oldHolder{0};
int g_oldDepth = 0;
std::atomic<int> g_oldGame{0};
uint64_t g_oldWaitUs = 0;
constexpr int kTimedOut = (int)0x80028005;   // SCE_KERNEL_ERROR_WAIT_TIMEOUT

void waitRaisingOld(int me) {
    const uint64_t t0 = sceKernelGetProcessTimeWide();
    struct { int tid, priority; } raised[4];
    int n = 0;
    for (;;) {
        const int holder = g_oldHolder.load();
        bool known = !holder || holder == me || n == 4;
        for (int i = 0; i < n; ++i) known = known || raised[i].tid == holder;
        if (!known) {
            SceKernelThreadInfo info{};
            info.size = sizeof info;
            if (sceKernelGetThreadInfo(holder, &info) >= 0 &&
                info.currentPriority > malloc_lock::kRaisedPriority &&
                sceKernelChangeThreadPriority(holder, malloc_lock::kRaisedPriority) >= 0)
                raised[n++] = {holder, info.currentPriority};
        }
        unsigned int us = 1000;
        const int rc = sceKernelLockLwMutex(&g_oldMutex, 1, &us);
        if (rc >= 0) break;
        if (rc != kTimedOut) { sceKernelLockLwMutex(&g_oldMutex, 1, nullptr); break; }
    }
    while (n--) sceKernelChangeThreadPriority(raised[n].tid, raised[n].priority);
    g_oldWaitUs += sceKernelGetProcessTimeWide() - t0;
}

} // namespace

namespace vita_malloc_lock {
void useOldLock() {
    if (g_lock.unlocked()) g_useOld = true;
}
void raiseFor(int gameThread) {
    g_lock.raiseFor(gameThread);
    g_oldGame.store(gameThread);
}
uint64_t takeWaitUs() {
    if (g_useOld) {
        const uint64_t us = g_oldWaitUs;
        g_oldWaitUs = 0;
        return us;
    }
    return g_lock.takeWaitUs();
}
Stats takeStats() {
    if (g_useOld) return Stats{};
    const malloc_lock::Stats s = g_lock.takeStats();
    return Stats{s.waits, s.raises, s.selfRestores, s.gameRestores,
                 s.restoreFails, s.maxWaitUs, s.maxHolder};
}
} // namespace vita_malloc_lock

extern "C" {
void __real__init_vita_malloc(void);
void __wrap__init_vita_malloc(void) {   // before the first malloc
    __real__init_vita_malloc();
    sceKernelCreateLwMutex(&g_oldMutex, "malloc", 2 /* recursive */, 0, nullptr);
    g_gameSema = sceKernelCreateSema("malloc_g", 0, 0, 1, nullptr);
    g_otherSema = sceKernelCreateSema("malloc_o", SCE_KERNEL_ATTR_THREAD_PRIO, 0, 1, nullptr);
    if (g_gameSema < 0 || g_otherSema < 0) g_useOld = true;
}
void __wrap___malloc_lock(struct _reent *) {
    if (g_useOld) {
        const int me = sceKernelGetThreadId();
        if (me != g_oldGame.load(std::memory_order_relaxed)) sceKernelLockLwMutex(&g_oldMutex, 1, nullptr);
        else if (sceKernelTryLockLwMutex(&g_oldMutex, 1) < 0) waitRaisingOld(me);
        if (g_oldDepth++ == 0) g_oldHolder.store(me, std::memory_order_relaxed);
        return;
    }
    g_lock.lock();
}
void __wrap___malloc_unlock(struct _reent *) {
    if (g_useOld) {
        if (--g_oldDepth == 0) g_oldHolder.store(0, std::memory_order_relaxed);
        sceKernelUnlockLwMutex(&g_oldMutex, 1);
        return;
    }
    g_lock.unlock();
}
}
#endif

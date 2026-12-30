#ifdef VITA
#include "vita_stall_log.h"
#include "vita_malloc_lock.h"
#include "vita_mem.h"

#include <atomic>
#include <cstdio>

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

namespace {
constexpr int kMax = 48;
// Every thread the app starts, V8's and the pthread ones included (the
// linker sends their sceKernelCreateThread calls here).
std::atomic<int> g_tids[kMax];
std::atomic<int> g_count{0};
std::atomic<bool> g_on{false};
int g_game = -1;             // the game thread's place in g_tids
std::atomic<uint64_t> g_frameStart{0};

struct Seen { int status, waitType, waitId; };
uint64_t g_before[kMax];     // CPU time at the start of the frame
Seen g_seen[kMax];           // state 60 ms into it
std::atomic<uint64_t> g_seenFrame{0};
// What the game thread was doing, looked at every 10 ms of the frame. Written
// by watchThread while looksFrame is the running frame.
struct Wait { int type, id, times; };
constexpr int kWaits = 8;
Wait g_waits[kWaits];
int g_looks = 0, g_ran = 0, g_noCore = 0;
std::atomic<uint64_t> g_looksFrame{0};

void lookAtGame(uint64_t start) {
    if (g_looksFrame.load() != start) {
        for (Wait &w : g_waits) w = Wait{0, 0, 0};
        g_looks = g_ran = g_noCore = 0;
        g_looksFrame.store(start);
    }
    SceKernelThreadInfo info{};
    info.size = sizeof info;
    if (g_game < 0 || sceKernelGetThreadInfo(g_tids[g_game].load(), &info) < 0) return;
    ++g_looks;
    if (info.status & 1) ++g_ran;
    else if (info.status & 2) ++g_noCore;
    else for (Wait &w : g_waits) {
        if (w.times && (w.type != (int)info.waitType || w.id != (int)info.waitId)) continue;
        w.type = (int)info.waitType; w.id = (int)info.waitId; ++w.times;
        break;
    }
}

void addThread(int tid) {
    if (tid < 0) return;
    const int n = g_count.load();
    for (int i = 0; i < n && i < kMax; ++i) {   // a finished thread's place
        SceKernelThreadInfo info{};
        info.size = sizeof info;
        int old = g_tids[i].load();
        if (old && sceKernelGetThreadInfo(old, &info) < 0 &&
            g_tids[i].compare_exchange_strong(old, tid)) return;
    }
    const int i = g_count.fetch_add(1);
    if (i < kMax) g_tids[i].store(tid);
}

int threads() { const int n = g_count.load(); return n < kMax ? n : kMax; }

int watchThread(SceSize, void *) {
    uint64_t done = 0;
    for (;;) {
        sceKernelDelayThread(10000);
        const uint64_t start = g_frameStart.load();
        if (!start) continue;
        lookAtGame(start);
        if (start == done || sceKernelGetProcessTimeWide() - start < 60000) continue;
        done = start;
        for (int i = 0; i < threads(); ++i) {
            SceKernelThreadInfo info{};
            info.size = sizeof info;
            const int tid = g_tids[i].load();
            const bool ok = tid && sceKernelGetThreadInfo(tid, &info) >= 0;
            g_seen[i] = ok ? Seen{(int)info.status, (int)info.waitType, (int)info.waitId} : Seen{0, 0, 0};
        }
        g_seenFrame.store(start);
    }
    return 0;
}
} // namespace

extern "C" SceUID __real_sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int priority,
                                               SceSize stack, SceUInt attr, int affinity,
                                               const SceKernelThreadOptParam *option);
extern "C" SceUID __wrap_sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int priority,
                                               SceSize stack, SceUInt attr, int affinity,
                                               const SceKernelThreadOptParam *option) {
    const SceUID tid = __real_sceKernelCreateThread(name, entry, priority, stack, attr, affinity, option);
    addThread(tid);
    return tid;
}

namespace vita_stall_log {
void start(int gameThreadId) {
    if (!vita_mem::ux0DataMayExist("ux0:/data/runtime_stall_log.flag")) return;
    addThread(gameThreadId);
    for (int i = 0; i < threads(); ++i) if (g_tids[i].load() == gameThreadId) g_game = i;
    const SceUID th = sceKernelCreateThread("stall_watch", watchThread, 90, 16 * 1024, 0,
                                            SCE_KERNEL_CPU_MASK_USER_1, nullptr);
    if (th < 0) return;
    sceKernelStartThread(th, 0, nullptr);
    g_on.store(true);
}

bool on() { return g_on.load(std::memory_order_relaxed); }

void frameBegin() {
    if (!on()) return;
    vita_malloc_lock::takeStats();
    for (int i = 0; i < threads(); ++i) {
        SceKernelThreadInfo info{};
        info.size = sizeof info;
        const int tid = g_tids[i].load();
        g_before[i] = tid && sceKernelGetThreadInfo(tid, &info) >= 0 ? (uint64_t)info.runClocks : 0;
    }
    g_frameStart.store(sceKernelGetProcessTimeWide());
}

void frameEnd(uint64_t frameUs, void (*out)(const char *line)) {
    if (!on()) return;
    const uint64_t start = g_frameStart.exchange(0);
    if (frameUs < 100000u || !start) return;
    const bool seen = g_seenFrame.load() == start;
    char line[240];
    snprintf(line, sizeof line, "[threads] frame of %.1f ms, %d threads known%s\n", frameUs / 1000.0, threads(),
             seen ? "" : ", no look at them during it");
    out(line);
    for (int i = 0; i < threads(); ++i) {
        SceKernelThreadInfo info{};
        info.size = sizeof info;
        const int tid = g_tids[i].load();
        const int rc = tid ? sceKernelGetThreadInfo(tid, &info) : -1;
        if (rc < 0) {
            if (i == g_game) { snprintf(line, sizeof line, "[threads]   game thread: rc=0x%x\n", (unsigned)rc); out(line); }
            continue;
        }
        const uint64_t ran = (uint64_t)info.runClocks - g_before[i];
        const Seen s = seen ? g_seen[i] : Seen{0, 0, 0};
        // Status: 1 running, 2 ready but not getting its core, 4 on hold, 8 waiting.
        if (i != g_game && ran < 1000 && !(s.status & 3)) continue;
        snprintf(line, sizeof line, "[threads]   %-16.31s 0x%x prio=%d cores=0x%x cpu=%.1f status=%d wait=0x%x on 0x%x\n",
                 info.name, (unsigned)tid, info.currentPriority, (unsigned)info.currentCpuAffinityMask,
                 ran / 1000.0, s.status, (unsigned)s.waitType, (unsigned)s.waitId);
        out(line);
    }
    if (g_looksFrame.load() != start || !g_looks) return;
    snprintf(line, sizeof line, "[threads]   game thread, %d looks: running=%d ready without a core=%d\n",
             g_looks, g_ran, g_noCore);
    out(line);
    for (const Wait &w : g_waits) {
        if (!w.times) break;
        SceKernelSemaInfo sema{};
        sema.size = sizeof sema;
        const bool named = sceKernelGetSemaInfo(w.id, &sema) >= 0 && sema.name[0];
        snprintf(line, sizeof line, "[threads]   game thread, %d looks: waiting 0x%x on 0x%x %.31s\n",
                 w.times, (unsigned)w.type, (unsigned)w.id, named ? sema.name : "");
        out(line);
    }
    const vita_malloc_lock::Stats ms = vita_malloc_lock::takeStats();
    if (ms.waits || ms.raises || ms.restoreFails) {
        snprintf(line, sizeof line,
                 "[threads]   malloc lock: waits=%u max=%.2fms holder=0x%x raises=%u self=%u game=%u fail=%u\n",
                 ms.waits, ms.maxWaitUs / 1000.0, (unsigned)ms.maxHolder,
                 ms.raises, ms.selfRestores, ms.gameRestores, ms.restoreFails);
        out(line);
    }
}
} // namespace vita_stall_log
#endif

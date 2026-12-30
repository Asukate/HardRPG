#pragma once
#include <cstdint>
// See vita_malloc_lock.cpp. Vita only.
namespace vita_malloc_lock {
struct Stats {
    uint32_t waits = 0;
    uint32_t raises = 0;
    uint32_t selfRestores = 0;
    uint32_t gameRestores = 0;
    uint32_t restoreFails = 0;
    uint64_t maxWaitUs = 0;
    int maxHolder = 0;
};
void useOldLock();               // call before any other thread starts (off switch)
void raiseFor(int gameThread);   // 0: a plain lock
uint64_t takeWaitUs();           // the game's waits since the last call (its thread)
Stats takeStats();               // stall-log stats since the last call (game thread)
}

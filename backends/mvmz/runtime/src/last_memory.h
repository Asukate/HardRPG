#pragma once
#include <cstddef>

// What is tried, and in which order, when a C++ allocation is refused and the
// caches have already been given back. On the Vita there are no exceptions: an
// allocation nobody can serve ends the game.
namespace last_memory {

enum class Who { Main, Render, Worker };
enum class By { Nobody, Reserve, Copies, Kernel, Waiting };

inline const char *name(By by) {
    switch (by) {
    case By::Reserve: return "the reserve";
    case By::Copies: return "picture copies";
    case By::Kernel: return "system memory";
    case By::Waiting: return "waiting";
    default: return "nobody";
    }
}

constexpr int kTicksMain = 100, kTicksWorker = 1500;   // 10 ms each

// E: void *again(n)            the ordinary allocation once more
//    void *system(n)           kernel memory, closer to its end than usual
//    size_t reserve()          size of the reserve, 0 once it is given away
//    void giveReserve()
//    size_t dropCopies(who, n) frees copies of pictures; Main and Render only
//    void askCleanup()         the main thread cleans up after its frame
//    unsigned cleanups()       how many of those have ended
//    void tick()               10 ms pass
template <class E>
void *get(E &e, size_t n, Who who, By &by, int &ticks) {
    ticks = 0;
    by = By::Reserve;
    const size_t reserve = e.reserve();
    if (reserve >= n) {
        e.giveReserve();
        if (void *p = e.again(n)) return p;
    }
    by = By::Copies;
    if (who != Who::Worker && e.dropCopies(who, n))
        if (void *p = e.again(n)) return p;
    by = By::Kernel;
    if (void *p = e.system(n)) return p;
    if (reserve && reserve < n) {   // too small alone, but it may join its neighbours
        by = By::Reserve;
        e.giveReserve();
        if (void *p = e.again(n)) return p;
    }
    // Other threads may hold big blocks for a moment. Only a worker can wait for
    // the main thread's clean-up: that one runs after the frame and needs the
    // render thread.
    by = By::Waiting;
    const unsigned before = e.cleanups();
    const int most = who == Who::Worker ? kTicksWorker : kTicksMain;
    for (; ticks < most; ++ticks) {
        if (who == Who::Worker) {
            const unsigned done = e.cleanups() - before;
            if (done >= 2) break;
            if (!done) e.askCleanup();
        }
        e.tick();
        if (void *p = e.again(n)) return p;
        if (void *p = e.system(n)) return p;
    }
    by = By::Nobody;
    return nullptr;
}

} // namespace last_memory

// A refused allocation: who helps, in which order, and who must not wait.
#include "last_memory.h"
#include <cstdio>
#include <cstdlib>
using namespace last_memory;
constexpr size_t MB = 1u << 20;

struct Fake {
    size_t largest = 0;        // what an ordinary allocation can get
    size_t kernel = 0;         // what the last kernel memory can give
    size_t reserveSize = 8 * MB, copies = 0, freedByCleanup = 0;
    size_t neighbours = 0;     // free memory next to the reserve
    int cleanupTakes = 50, asked = -1, now = 0, dropCalls = 0, otherThreadEnds = -1;
    unsigned done = 0;
    char block;
    void *again(size_t n) { return n <= largest ? &block : nullptr; }
    void *system(size_t n) { return n <= kernel ? &block : nullptr; }
    size_t reserve() { return reserveSize; }
    void giveReserve() { size_t r = reserveSize + neighbours; reserveSize = 0; if (r > largest) largest = r; }
    size_t dropCopies(Who, size_t) { ++dropCalls; size_t c = copies; copies = 0; if (c > largest) largest = c; return c; }
    void askCleanup() { if (asked < 0) asked = now; }
    unsigned cleanups() { return done; }
    void tick() {
        ++now;
        if (asked >= 0 && now - asked >= cleanupTakes) { ++done; asked = now; if (freedByCleanup > largest) largest = freedByCleanup; }
        if (now == otherThreadEnds) largest = 64 * MB;
    }
};
static int bad = 0;
static void check(const char *what, Fake f, size_t n, Who who, By want, int maxTicks) {
    By by; int ticks;
    void *p = get(f, n, who, by, ticks);
    const bool ok = by == want && (p != nullptr) == (want != By::Nobody) && ticks <= maxTicks &&
                    (who != Who::Worker || f.dropCalls == 0) && (who == Who::Worker || f.asked < 0);
    printf("%s %s: %s after %d ticks\n", ok ? "ok  " : "FAIL", what, name(by), ticks);
    bad += !ok;
}
int main() {
    Fake f;
    check("small, main: the reserve is enough", f, 1 * MB, Who::Main, By::Reserve, 0);
    f = {}; f.copies = 20 * MB;
    check("12 MB, main: picture copies go", f, 12 * MB, Who::Main, By::Copies, 0);
    f = {}; f.copies = 4 * MB; f.kernel = 14 * MB;
    check("12 MB, main: copies are too few, system memory", f, 12 * MB, Who::Main, By::Kernel, 0);
    f = {}; f.neighbours = 6 * MB;
    check("12 MB, main: the reserve and its neighbours", f, 12 * MB, Who::Main, By::Reserve, 0);
    f = {}; f.reserveSize = 0; f.copies = 2 * MB;
    check("1 MB, main, reserve gone: picture copies", f, 1 * MB, Who::Main, By::Copies, 0);
    f = {}; f.reserveSize = 0; f.otherThreadEnds = 30;
    check("12 MB, main: another thread finishes", f, 12 * MB, Who::Main, By::Waiting, 30);
    f = {}; f.reserveSize = 0;
    check("12 MB, main: nothing helps, within a second", f, 12 * MB, Who::Main, By::Nobody, kTicksMain);
    f = {}; f.reserveSize = 0; f.freedByCleanup = 16 * MB;
    check("12 MB, worker: the clean-up helps", f, 12 * MB, Who::Worker, By::Waiting, 60);
    check("12 MB, render thread: never waits for a clean-up", f, 12 * MB, Who::Render, By::Nobody, kTicksMain);
    f = {}; f.reserveSize = 0;
    check("12 MB, worker: gives up after two clean-ups", f, 12 * MB, Who::Worker, By::Nobody, 110);
    f = {}; f.reserveSize = 0; f.cleanupTakes = 1 << 30;
    check("12 MB, worker: gives up when no clean-up comes", f, 12 * MB, Who::Worker, By::Nobody, kTicksWorker);
    return bad != 0;
}

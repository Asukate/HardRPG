// Tests for malloc_lock.h: recursion, mutual exclusion, priority raising of a
// starved holder, game-first hand-over, race-safe priority restoration, and
// plain mode (game == 0).
#include "../src/malloc_lock.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

namespace {

constexpr int kMaxThreads = 32;

struct FakeSema {
    std::mutex mu;
    std::condition_variable cv;
    int count = 0;

    void signal() {
        std::lock_guard<std::mutex> lk(mu);
        if (count < 1) {
            count = 1;
            cv.notify_one();
        }
    }
    void wait(unsigned us) {
        std::unique_lock<std::mutex> lk(mu);
        if (count > 0) {
            --count;
            return;
        }
        if (cv.wait_for(lk, std::chrono::microseconds(us), [&] { return count > 0; }))
            --count;
    }
    void reset() {
        std::lock_guard<std::mutex> lk(mu);
        count = 0;
    }
};

struct FakeKernel {
    FakeSema gameSema;
    FakeSema otherSema;
    std::mutex prioMu;
    std::condition_variable prioCv;
    int prio[kMaxThreads]{};
    // Optional hook fired inside setPriority(tid, kRaisedPriority) to test
    // holder-unlocks-during-raise races.
    void (*onRaiseHook)(int tid) = nullptr;
    // As on the Vita: lowering another thread says it worked and does nothing.
    bool deafToLowering = false;

    void reset() {
        gameSema.reset();
        otherSema.reset();
        std::lock_guard<std::mutex> lk(prioMu);
        for (int &p : prio) p = 160;
        onRaiseHook = nullptr;
        deafToLowering = false;
    }
};

FakeKernel g_kern;
thread_local int g_tid = 1;

struct TestOps {
    static int threadId() { return g_tid; }
    static uint64_t nowUs() {
        return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }
    static int getPriority(int tid) {
        if (tid <= 0 || tid >= kMaxThreads) return -1;
        std::lock_guard<std::mutex> lk(g_kern.prioMu);
        return g_kern.prio[tid];
    }
    static int setPriority(int tid, int prio) {
        const int target = tid == 0 ? g_tid : tid;
        if (target <= 0 || target >= kMaxThreads) return -1;
        void (*hook)(int) = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_kern.prioMu);
            if (g_kern.deafToLowering && target != g_tid && prio > g_kern.prio[target]) return 0;
            g_kern.prio[target] = prio;
            if (prio == malloc_lock::kRaisedPriority) hook = g_kern.onRaiseHook;
        }
        g_kern.prioCv.notify_all();
        if (hook) hook(target);
        return 0;
    }
    static void waitGame(unsigned us) { g_kern.gameSema.wait(us); }
    static void signalGame() { g_kern.gameSema.signal(); }
    static void waitOther(unsigned us) { g_kern.otherSema.wait(us); }
    static void signalOther() { g_kern.otherSema.signal(); }
};

void check(bool ok, const char *what) {
    if (ok) return;
    std::printf("FAIL: %s\n", what);
    std::fflush(stdout);
    std::_Exit(1);
}

void setThreadPrio(int tid, int prio) {
    std::lock_guard<std::mutex> lk(g_kern.prioMu);
    g_kern.prio[tid] = prio;
}

int getThreadPrio(int tid) {
    std::lock_guard<std::mutex> lk(g_kern.prioMu);
    return g_kern.prio[tid];
}

// 1. Recursive lock/unlock on one thread and mutual exclusion across 6 threads.
void testRecursionAndExclusion() {
    g_kern.reset();
    malloc_lock::Lock<TestOps> lk;
    g_tid = 1;
    lk.raiseFor(1);

    check(lk.unlocked(), "starts unlocked");
    lk.lock();
    lk.lock();
    lk.lock();
    check(!lk.unlocked(), "locked at depth 3");
    lk.unlock();
    lk.unlock();
    check(!lk.unlocked(), "still locked at depth 1");
    lk.unlock();
    check(lk.unlocked(), "unlocked at depth 0");

    int shared = 0;
    constexpr int kThreads = 6;
    constexpr int kIters = 15000;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            g_tid = t + 1;
            setThreadPrio(g_tid, t == 0 ? 160 : (t <= 2 ? 170 : 175));
            for (int i = 0; i < kIters; ++i) {
                lk.lock();
                if ((i & 7) == 0) lk.lock();
                ++shared;
                if ((i & 7) == 0) lk.unlock();
                lk.unlock();
            }
        });
    }
    for (auto &th : threads) th.join();
    check(shared == kThreads * kIters, "mutual exclusion kept across 6 threads");
    check(lk.unlocked(), "unlocked after contention stress");
    for (int tid = 1; tid <= kThreads; ++tid) {
        const int expect = tid == 1 ? 160 : (tid <= 3 ? 170 : 175);
        check(getThreadPrio(tid) == expect, "no thread left at raised priority after stress");
    }
}

// 2. Starved low-priority holder: simulates Vita Cores 1+2 occupied by prio-175
// image workers so a prio-175/180 holder cannot run until raised to <= 145.
void testStarvedHolderRaisedAndSelfRestored() {
    g_kern.reset();
    malloc_lock::Lock<TestOps> lk;
    constexpr int kGame = 1, kWorker = 2;
    setThreadPrio(kGame, 160);
    setThreadPrio(kWorker, 175);
    lk.raiseFor(kGame);

    std::atomic<bool> workerLocked{false};
    std::thread worker([&] {
        g_tid = kWorker;
        lk.lock();
        workerLocked.store(true, std::memory_order_release);
        // Simulate losing its core: cannot progress until priority <= 145.
        {
            std::unique_lock<std::mutex> ul(g_kern.prioMu);
            const bool ok = g_kern.prioCv.wait_for(
                ul, std::chrono::seconds(2),
                [&] { return g_kern.prio[kWorker] <= malloc_lock::kRaisedPriority; });
            check(ok, "starved worker was raised to <= 145");
        }
        lk.unlock();
        // Immediately upon returning from unlock(), priority must already be restored.
        check(getThreadPrio(kWorker) == 175, "worker priority restored before unlock returned");
    });

    while (!workerLocked.load(std::memory_order_acquire)) std::this_thread::yield();
    g_tid = kGame;
    lk.lock();
    lk.unlock();
    worker.join();

    const malloc_lock::Stats st = lk.takeStats();
    check(st.waits == 1 && st.raises == 1, "recorded 1 wait and 1 raise");
    check(st.selfRestores + st.gameRestores >= 1 && st.restoreFails == 0, "restore succeeded");
    check(st.maxHolder == kWorker, "identified starved worker as holder");
    check(getThreadPrio(kWorker) == 175, "worker priority restored to 175");
}

// 3. Game-first hand-over: when 4 background workers AND the game thread wait
// for a held lock, the game thread acquires it first when the holder unlocks.
void testGameFirstHandover() {
    g_kern.reset();
    malloc_lock::Lock<TestOps> lk;
    constexpr int kGame = 1, kHolder = 2;
    setThreadPrio(kGame, 160);
    setThreadPrio(kHolder, 170);
    lk.raiseFor(kGame);

    std::atomic<bool> holderHasLock{false};
    std::atomic<bool> releaseHolder{false};
    std::thread holder([&] {
        g_tid = kHolder;
        lk.lock();
        holderHasLock.store(true, std::memory_order_release);
        while (!releaseHolder.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        lk.unlock();
    });
    while (!holderHasLock.load(std::memory_order_acquire)) std::this_thread::yield();

    std::atomic<int> firstWinner{0};
    std::atomic<int> workersStarted{0};
    std::vector<std::thread> workers;
    for (int i = 0; i < 4; ++i) {
        workers.emplace_back([&, i] {
            g_tid = 3 + i;
            setThreadPrio(g_tid, 175);
            workersStarted.fetch_add(1, std::memory_order_release);
            lk.lock();
            int expected = 0;
            firstWinner.compare_exchange_strong(expected, g_tid);
            lk.unlock();
        });
    }
    while (workersStarted.load(std::memory_order_acquire) < 4) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

    // Now the game thread enters wait; once it raises holder, release holder.
    std::thread releaser([&] {
        std::unique_lock<std::mutex> ul(g_kern.prioMu);
        g_kern.prioCv.wait_for(ul, std::chrono::seconds(2),
                               [&] { return g_kern.prio[kHolder] <= malloc_lock::kRaisedPriority; });
        releaseHolder.store(true, std::memory_order_release);
    });

    g_tid = kGame;
    lk.lock();
    int expected = 0;
    firstWinner.compare_exchange_strong(expected, kGame);
    lk.unlock();

    releaser.join();
    holder.join();
    for (auto &w : workers) w.join();

    check(firstWinner.load() == kGame, "game thread acquired lock ahead of 4 queued workers");
    check(getThreadPrio(kHolder) == 170, "holder priority restored to 170");
}

// 4. Race: holder unlocks WHILE game thread is inside setPriority(holder, 145).
// The holder did not see raised_ on unlock, so the game thread's owner_ check
// must immediately restore holder's priority (zero leaked 145).
static malloc_lock::Lock<TestOps> *g_raceLock = nullptr;
static std::atomic<bool> g_allowRaceUnlock{false};
static std::atomic<bool> g_raceUnlocked{false};

void testUnlockDuringRaiseRestoresPriority() {
    g_kern.reset();
    malloc_lock::Lock<TestOps> lk;
    g_raceLock = &lk;
    g_allowRaceUnlock.store(false);
    g_raceUnlocked.store(false);

    constexpr int kGame = 1, kWorker = 2;
    setThreadPrio(kGame, 160);
    setThreadPrio(kWorker, 170);
    lk.raiseFor(kGame);

    g_kern.onRaiseHook = [](int) {
        g_allowRaceUnlock.store(true, std::memory_order_release);
        while (!g_raceUnlocked.load(std::memory_order_acquire)) std::this_thread::yield();
    };

    std::atomic<bool> locked{false};
    std::thread worker([&] {
        g_tid = kWorker;
        lk.lock();
        locked.store(true, std::memory_order_release);
        while (!g_allowRaceUnlock.load(std::memory_order_acquire)) std::this_thread::yield();
        lk.unlock();
        g_raceUnlocked.store(true, std::memory_order_release);
    });
    while (!locked.load(std::memory_order_acquire)) std::this_thread::yield();

    g_tid = kGame;
    lk.lock();
    lk.unlock();
    worker.join();

    check(getThreadPrio(kWorker) == 170, "priority restored even when holder unlocked mid-raise");
    const malloc_lock::Stats st = lk.takeStats();
    check(st.gameRestores >= 1 && st.restoreFails == 0, "game thread restored leaked raise");
}

// 5. Higher-priority holder (audio mixer 120 / stream decode 140) is never lowered.
void testHighPriorityHolderNotLowered() {
    g_kern.reset();
    malloc_lock::Lock<TestOps> lk;
    constexpr int kGame = 1, kAudio = 2;
    setThreadPrio(kGame, 160);
    setThreadPrio(kAudio, 120);
    lk.raiseFor(kGame);

    std::atomic<bool> locked{false};
    std::thread audio([&] {
        g_tid = kAudio;
        lk.lock();
        locked.store(true, std::memory_order_release);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(getThreadPrio(kAudio) == 120, "audio priority untouched while holding lock");
        lk.unlock();
    });
    while (!locked.load(std::memory_order_acquire)) std::this_thread::yield();

    g_tid = kGame;
    lk.lock();
    lk.unlock();
    audio.join();

    const malloc_lock::Stats st = lk.takeStats();
    check(st.raises == 0, "did not raise or lower prio-120 audio thread");
    check(getThreadPrio(kAudio) == 120, "audio priority still 120");
}

// 6. Plain mode (game == 0): behaves as a plain recursive lock, no raising.
void testPlainMode() {
    g_kern.reset();
    malloc_lock::Lock<TestOps> lk;
    lk.raiseFor(0);

    int shared = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            g_tid = t + 1;
            setThreadPrio(g_tid, 175);
            for (int i = 0; i < 5000; ++i) {
                lk.lock();
                ++shared;
                lk.unlock();
            }
        });
    }
    for (auto &th : threads) th.join();
    check(shared == 20000, "plain mode exclusion");
    check(lk.takeWaitUs() == 0, "plain mode records zero game wait");
    const malloc_lock::Stats st = lk.takeStats();
    check(st.raises == 0 && st.waits == 0, "plain mode performs no raises");
}

// 7. Drawing and vitaGL's clean-up raise a starved holder like the game does;
// V8's helpers and the loaders do not.
void testOtherWaitersRaise() {
    for (const int prio : {150, 160, 170}) {
        g_kern.reset();
        malloc_lock::Lock<TestOps> lk;
        lk.raiseFor(1);
        setThreadPrio(2, 175);
        setThreadPrio(3, prio);
        g_tid = 2;
        lk.lock();
        std::thread waiter([&] { g_tid = 3; lk.lock(); lk.unlock(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        check(getThreadPrio(2) == (prio <= malloc_lock::kRaisingPriority ? malloc_lock::kRaisedPriority : 175),
              "only a thread that is waited for raises the holder");
        lk.unlock();
        check(getThreadPrio(2) == 175, "holder back at its own priority");
        waiter.join();
        check(lk.takeWaitUs() == 0, "not counted as a wait of the game");
        if (prio > malloc_lock::kRaisingPriority) continue;
        // A holder on record at its own priority is raised again.
        g_tid = 2; lk.lock();
        std::thread again([&] { g_tid = 3; lk.lock(); lk.unlock(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        setThreadPrio(2, 175);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        check(getThreadPrio(2) == malloc_lock::kRaisedPriority, "raised again while on record");
        lk.unlock();
        again.join();
        check(getThreadPrio(2) == 175, "back at its own priority after both");
    }
}

// 8. Several threads raising at once leave nobody raised.
void testManyRaisers(bool deaf) {
    g_kern.reset();
    g_kern.deafToLowering = deaf;
    malloc_lock::Lock<TestOps> lk;
    lk.raiseFor(1);
    const int prios[] = {160, 150, 160, 140, 170, 175, 175, 180};
    std::vector<std::thread> threads;
    int shared = 0;
    for (int t = 0; t < 8; ++t) setThreadPrio(t + 1, prios[t]);
    for (int t = 0; t < 8; ++t) threads.emplace_back([&, t] {
        g_tid = t + 1;
        for (int i = 0; i < 6000; ++i) {
            lk.lock();
            ++shared;
            if (i % 97 == 0) std::this_thread::sleep_for(std::chrono::microseconds(300));
            lk.unlock();
        }
    });
    for (auto &th : threads) th.join();
    // A raise that came too late is undone at the thread's next unlock.
    for (int t = 0; t < 8; ++t) { g_tid = t + 1; lk.lock(); lk.unlock(); }
    check(shared == 8 * 6000, "mutual exclusion with many raisers");
    for (int t = 0; t < 8; ++t) check(getThreadPrio(t + 1) == prios[t], "nobody left raised");
    check(lk.takeStats().restoreFails == 0, "every restore worked");
}

} // namespace

int main() {
    // Watchdog so a deadlock fails fast instead of hanging ctest.
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(20));
        check(false, "timeout: possible deadlock in malloc_lock");
    }).detach();

    testRecursionAndExclusion();
    testStarvedHolderRaisedAndSelfRestored();
    testGameFirstHandover();
    testUnlockDuringRaiseRestoresPriority();
    testHighPriorityHolderNotLowered();
    testPlainMode();
    testOtherWaitersRaise();
    testManyRaisers(false);
    testManyRaisers(true);
    std::puts("malloc_lock: all checks passed");
    return 0;
}

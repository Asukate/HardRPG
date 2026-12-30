// The lock around V8's code window on the Vita (v8/vita-src/code_write_lock.h):
// nesting, exclusion, and the freeze of 2026-12-23, where one thread owned the
// window and waited for a mutex whose owner waited for the window.
#include "../../v8/vita-src/code_write_lock.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

static std::atomic<int> g_open{0};
static std::atomic<bool> g_bad{false};
static std::atomic<uintptr_t> g_nextId{1};

struct HostPlatform {
    static uintptr_t ThreadId() { static thread_local uintptr_t id = g_nextId++; return id; }
    static void Yield() { std::this_thread::yield(); }
    static void Sleep() { std::this_thread::sleep_for(std::chrono::microseconds(50)); }
    static void Open() { if (g_open.fetch_add(1) != 0) g_bad = true; }
    static void Close() { if (g_open.fetch_sub(1) != 1) g_bad = true; }
};
static CodeWriteLock<HostPlatform> g_code;
static std::atomic<uint32_t> g_mutex{0};

// The same shape as lockWord() in vita_v8_sync_wrap.cpp.
static void lockMutex(bool pause) {
    int depth = 0;
    bool checked = false;
    while (g_mutex.exchange(1) != 0) {
        if (pause && !checked) { checked = true; depth = g_code.Pause(); }
        HostPlatform::Sleep();
    }
    if (depth) g_code.Resume(depth);
}
static void unlockMutex() { g_mutex = 0; }

static void check(bool ok, const char *what) {
    if (ok) return;
    std::printf("FAIL %s\n", what);
    std::fflush(stdout);
    std::_Exit(1);
}

int main(int argc, char **) {
    const bool pause = argc < 2;  // any argument: the old behaviour, must hang
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(20));
        check(false, "deadlock: threads did not finish in 20 s");
    }).detach();

    g_code.Leave();  // not the owner: nothing happens
    check(g_code.Pause() == 0 && g_open == 0, "pause without the lock");
    g_code.Enter(); g_code.Enter();
    check(g_open == 1, "one open for nested enters");
    const int depth = g_code.Pause();
    check(depth == 2 && g_open == 0, "pause gives up both levels");
    std::thread([] { g_code.Enter(); g_code.Leave(); }).join();
    g_code.Resume(depth);
    check(g_open == 1, "resume opens again");
    g_code.Leave();
    check(g_open == 1, "still nested after resume");
    g_code.Leave();
    check(g_open == 0, "closed");

    // The freeze, step by step: A owns the window, B owns the mutex, then each
    // wants the other one.
    std::atomic<int> ready{0};
    auto meet = [&] { ready++; while (ready < 2) HostPlatform::Yield(); };
    std::thread a([&] { g_code.Enter(); meet(); lockMutex(pause); check(g_open == 1, "A writes again"); unlockMutex(); g_code.Leave(); });
    std::thread b([&] { lockMutex(pause); meet(); g_code.Enter(); g_code.Leave(); unlockMutex(); });
    a.join(); b.join();

    // The same two orders at random, many times.
    int counter = 0;
    std::thread t[4];
    for (int n = 0; n < 4; ++n) t[n] = std::thread([&, n] {
        for (int i = 0; i < 20000; ++i) {
            if ((n + i) & 1) { g_code.Enter(); lockMutex(pause); ++counter; unlockMutex(); g_code.Leave(); }
            else { lockMutex(pause); g_code.Enter(); ++counter; g_code.Leave(); unlockMutex(); }
        }
    });
    for (auto &x : t) x.join();
    check(counter == 80000, "mutex kept its exclusion");
    check(!g_bad && g_open == 0, "never two owners");
    std::puts("PASS");
}

// V8's slowest compiler: one thread, and none begun while it is held.
#undef NDEBUG
#include "../src/v8shim/turbofan_turns.h"
#include <cassert>
#include <cstdio>
#include <thread>
#include <libplatform/libplatform.h>

using namespace turbofan_turns;

// Like V8's: takes one function after the other from a queue.
struct Queue {
    std::atomic<int> left{0}, done{0}, running{0}, most{0};
};
struct Compile : v8::JobTask {
    Queue &q;
    explicit Compile(Queue &queue) : q(queue) {}
    void Run(v8::JobDelegate *d) override {
        const int now = ++q.running;
        int seen = q.most;
        while (now > seen && !q.most.compare_exchange_weak(seen, now)) {}
        while (!d->ShouldYield()) {
            int n = q.left;
            while (n > 0 && !q.left.compare_exchange_weak(n, n - 1)) {}
            if (n <= 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            ++q.done;
        }
        --q.running;
    }
    size_t GetMaxConcurrency(size_t n) const override { return (size_t)q.left + n; }
};

static bool until(const std::atomic<int> &v, int want) {
    for (int i = 0; i < 5000 && v != want; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return v == want;
}

static void queues(bool one) {
    auto base = v8::platform::NewDefaultPlatform(2);
    auto *p = new Platform(base.get(), one);
    Queue q;
    // Where the call stands tells the jobs apart: this file is not V8's.
    assert(!Platform::isTurbofan(v8::SourceLocation::Current()));
# line 1 "src/compiler-dispatcher/optimizing-compile-dispatcher.cc"
    auto job = p->PostJob(v8::TaskPriority::kUserVisible, std::make_unique<Compile>(q));
    assert(p->found());
    q.left = 40;
    job->NotifyConcurrencyIncrease();
    assert(until(q.done, 40) && until(q.running, 0));
    assert(!one || q.most == 1);
    // Held: what runs ends, nothing is begun, however often V8 asks.
    q.left = 200;
    job->NotifyConcurrencyIncrease();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    p->hold(true);
    assert(until(q.running, 0));
    const int left = q.left;
    assert(left > 0);
    job->NotifyConcurrencyIncrease();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    assert(q.left == left);
    // Let go: goes on without V8 asking again.
    p->hold(false);
    assert(until(q.left, 0) && until(q.running, 0) && q.done == 240);
    // V8 joins its job with an empty queue, held or not, and posts a new one.
    p->hold(true);
    job->Join();
    p->hold(false);
    delete p;
}

int main() {
    queues(true);
    queues(false);
    HoldRule r;
    assert(!r.next(false, 0));
    assert(r.next(true, 100));
    assert(r.next(false, 500));             // the frame that builds the map
    assert(r.next(true, 2500));
    assert(r.next(false, 3000) && !r.next(false, 3001));
    assert(r.next(true, 4000) && r.next(true, 13999) && !r.next(true, 14000));
    assert(!r.next(true, 60000));           // loads all the time
    assert(!r.next(false, 60600) && r.next(true, 60700));
    puts("turbofan turns: all checks passed");
}

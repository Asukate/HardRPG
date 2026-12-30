#pragma once
// When V8's slowest compiler, TurboFan, gets its turn. compilePlatform in
// quickjs_v8.cc has the off switches.
//
// V8 has two helper threads, on cores 1 and 2, above the threads that read
// files and decode pictures and sounds. TurboFan may use both; Maglev, the quick
// compiler, uses one. After a map change in Fear & Hunger 2 TurboFan has six
// times the work of Maglev (225 functions, 517 against 83 ms on a PC): about
// 8 s of both cores on the Vita. Meanwhile a picture waited 4-5 s to be read,
// and the game stood still for up to 0.5 s on what a thread without a core held.
// Version 0.7.5 had no TurboFan and none of this.
//
// Ranking the compilers below those threads was worse (the game waits for what a
// compiler holds), and so was keeping both of them to one core: a clean-up of
// the game's thread waits for every running compile, one of which got no core.
// So here a compile that runs is never slowed down. Instead:
//   one thread   one function at a time, the other core stays free
//   hold         none is begun while a new scene is built and its pictures come;
//                the game runs Maglev's code until then, as in 0.7.5
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <v8-platform.h>

namespace turbofan_turns {

struct Turns {
    bool oneThread = false;
    std::atomic<bool> held{false};
    std::atomic<uint32_t> busyMs{0};   // all threads together, so far
};

// Whether to hold, asked once a frame. The frame that builds a map takes up to
// 2 s and asks for its pictures at the end, so "loading" is let go half a second
// after it was last seen. Never for more than 10 s: something may load all the time.
class HoldRule {
public:
    bool next(bool loading, uint64_t ms) {
        if (loading) {
            if (!busy_) { busy_ = true; since_ = ms; }
            last_ = ms;
        } else if (busy_ && ms - last_ > 500) {
            busy_ = false;
        }
        return busy_ && ms - since_ < 10000;
    }

private:
    bool busy_ = false;
    uint64_t since_ = 0, last_ = 0;
};

class Delegate final : public v8::JobDelegate {
public:
    Delegate(v8::JobDelegate *base, const Turns &turns) : base_(base), turns_(turns) {}
    // V8 asks before it takes the next function from its queue.
    bool ShouldYield() override { return base_->ShouldYield() || turns_.held; }
    void NotifyConcurrencyIncrease() override { base_->NotifyConcurrencyIncrease(); }
    uint8_t GetTaskId() override { return base_->GetTaskId(); }
    bool IsJoiningThread() const override { return base_->IsJoiningThread(); }

private:
    v8::JobDelegate *base_;
    const Turns &turns_;
};

class Job final : public v8::JobTask {
public:
    Job(std::unique_ptr<v8::JobTask> job, Turns &turns) : job_(std::move(job)), turns_(turns) {}
    void Run(v8::JobDelegate *d) override {
        const auto t0 = std::chrono::steady_clock::now();
        Delegate delegate(d, turns_);
        job_->Run(&delegate);
        turns_.busyMs += (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
    }
    // `running` threads are at it: held, no other joins them.
    size_t GetMaxConcurrency(size_t running) const override {
        size_t most = job_->GetMaxConcurrency(running);
        if (turns_.oneThread && most > 1) most = 1;
        if (turns_.held && most > running) most = running;
        return most;
    }

private:
    std::unique_ptr<v8::JobTask> job_;
    Turns &turns_;
};

// V8's default platform, except that TurboFan's job is wrapped.
class Platform final : public v8::Platform {
public:
    Platform(v8::Platform *base, bool oneThread) : base_(base) { turns_.oneThread = oneThread; }

    // Game thread. V8's queue holds eight functions; when it is full the others
    // stay in Maglev's code and are asked for again later.
    void hold(bool on) {
        if (turns_.held.exchange(on) && !on && handle_) handle_->NotifyConcurrencyIncrease();
    }
    bool held() const { return turns_.held; }
    bool found() const { return found_; }
    uint32_t busyMs() const { return turns_.busyMs; }

    static bool isTurbofan(const v8::SourceLocation &where) {
        return where.FileName() && strstr(where.FileName(), "optimizing-compile-dispatcher");
    }

    v8::PageAllocator *GetPageAllocator() override { return base_->GetPageAllocator(); }
    v8::ThreadIsolatedAllocator *GetThreadIsolatedAllocator() override {
        return base_->GetThreadIsolatedAllocator();
    }
    v8::ZoneBackingAllocator *GetZoneBackingAllocator() override { return base_->GetZoneBackingAllocator(); }
    void OnCriticalMemoryPressure() override { base_->OnCriticalMemoryPressure(); }
    int NumberOfWorkerThreads() override { return base_->NumberOfWorkerThreads(); }
    std::shared_ptr<v8::TaskRunner> GetForegroundTaskRunner(v8::Isolate *i) override {
        return base_->GetForegroundTaskRunner(i);
    }
    std::shared_ptr<v8::TaskRunner> GetForegroundTaskRunner(v8::Isolate *i, v8::TaskPriority p) override {
        if (auto runner = base_->GetForegroundTaskRunner(i, p)) return runner;
        return base_->GetForegroundTaskRunner(i);
    }
    bool IdleTasksEnabled(v8::Isolate *i) override { return base_->IdleTasksEnabled(i); }
    double MonotonicallyIncreasingTime() override { return base_->MonotonicallyIncreasingTime(); }
    double CurrentClockTimeMillis() override { return base_->CurrentClockTimeMillis(); }
    StackTracePrinter GetStackTracePrinter() override { return base_->GetStackTracePrinter(); }
    v8::TracingController *GetTracingController() override { return base_->GetTracingController(); }

protected:
    std::unique_ptr<v8::JobHandle> CreateJobImpl(v8::TaskPriority p, std::unique_ptr<v8::JobTask> job,
                                                 const v8::SourceLocation &where) override {
        if (!isTurbofan(where)) return base_->CreateJob(p, std::move(job), where);
        found_ = true;
        return std::make_unique<Handle>(
            base_->CreateJob(p, std::make_unique<Job>(std::move(job), turns_), where), handle_);
    }
    void PostTaskOnWorkerThreadImpl(v8::TaskPriority p, std::unique_ptr<v8::Task> task,
                                    const v8::SourceLocation &where) override {
        if (p == v8::TaskPriority::kUserBlocking) base_->CallBlockingTaskOnWorkerThread(std::move(task), where);
        else if (p == v8::TaskPriority::kBestEffort) base_->CallLowPriorityTaskOnWorkerThread(std::move(task), where);
        else base_->CallOnWorkerThread(std::move(task), where);
    }
    void PostDelayedTaskOnWorkerThreadImpl(v8::TaskPriority, std::unique_ptr<v8::Task> task, double seconds,
                                           const v8::SourceLocation &where) override {
        base_->CallDelayedOnWorkerThread(std::move(task), seconds, where);
    }

private:
    // V8's handle for the job; `current` is the one to wake after a hold. All of
    // it on the game thread.
    class Handle final : public v8::JobHandle {
    public:
        Handle(std::unique_ptr<v8::JobHandle> base, v8::JobHandle *&current)
            : base_(std::move(base)), current_(current) { current_ = base_.get(); }
        ~Handle() override { forget(); }
        void NotifyConcurrencyIncrease() override { base_->NotifyConcurrencyIncrease(); }
        void Join() override { forget(); base_->Join(); }
        void Cancel() override { forget(); base_->Cancel(); }
        void CancelAndDetach() override { forget(); base_->CancelAndDetach(); }
        bool IsActive() override { return base_->IsActive(); }
        bool IsValid() override { return base_->IsValid(); }
        bool UpdatePriorityEnabled() const override { return base_->UpdatePriorityEnabled(); }
        void UpdatePriority(v8::TaskPriority p) override { base_->UpdatePriority(p); }

    private:
        void forget() { if (current_ == base_.get()) current_ = nullptr; }
        std::unique_ptr<v8::JobHandle> base_;
        v8::JobHandle *&current_;
    };

    v8::Platform *base_;
    Turns turns_;
    v8::JobHandle *handle_ = nullptr;
    bool found_ = false;
};

} // namespace turbofan_turns

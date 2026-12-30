#pragma once
// Recursive mutex for newlib's malloc on the PS Vita, with zero-gap owner
// tracking, game-thread priority hand-over, and immediate self-restore of
// raised priorities.
//
// Why a plain SceKernelLwMutex wrapper still stalled 200-400 ms while a map's
// pictures and sounds decoded on the Vita:
//   1. Ownership lived inside the LwMutex, while g_holder was written after
//      lock and cleared before unlock. When sceKernelUnlockLwMutex handed the
//      lock to a blocked prio-175/180 thread while both helper cores were held
//      by prio-175 picture decoders (no equal-priority time-slicing on Vita),
//      that thread became the lock owner in READY state with g_holder == 0.
//      The waiter saw holder == 0 and never raised it.
//   2. The LwMutex used FIFO queueing, so the game thread's 1 ms timeouts
//      repeatedly moved it behind background waiters.
//   3. Raised threads stayed at priority 145 until the game thread acquired
//      the lock, and cross-core restores could leave raised helpers at 145.
//
// Here ownership is a single atomic thread ID (`owner_`). A thread only owns
// the lock while actively running and winning CAS(0 -> me), so `owner_` is
// never 0 while locked. Waiting threads sleep on semaphores (never owning the
// lock while asleep). While `gameWaiting_` is set, non-game threads do not
// take the lock and unlock wakes the game thread directly.
//
// A raised thread lowers itself again, at its next unlock. On the Vita,
// lowering another thread returns 0 but often does nothing: V8's compilers
// kept 145, above drawing (150) on the same core, and no frame was drawn for
// up to 0.7 s (1.2 s once). So a raise stays on record until the raised thread
// itself has undone it, and nobody is raised for a wait shorter than kPatienceUs.
//
// Parameterized by Ops so tests/test_malloc_lock.cpp can verify it on a PC.
#include <atomic>
#include <cstdint>

namespace malloc_lock {

constexpr int kRaisedPriority = 145;   // above drawing (150), below playing sound (120-140)
// Threads at this rank or above it raise the holder too, not only the game's:
// drawing (150), vitaGL's clean-up (160, every buffer swap waits for it) and
// sound (120-140). V8's helpers (170) and the loaders (172-180) just wait.
constexpr int kRaisingPriority = 165;
constexpr unsigned kPatienceUs = 200;

struct Stats {
    uint32_t waits = 0;
    uint32_t raises = 0;
    uint32_t selfRestores = 0;
    uint32_t gameRestores = 0;
    uint32_t restoreFails = 0;
    uint64_t maxWaitUs = 0;
    int maxHolder = 0;
};

template <class Ops>
class Lock {
public:
    constexpr Lock() = default;

    void raiseFor(int gameThread) { game_.store(gameThread, std::memory_order_release); }
    int gameThread() const { return game_.load(std::memory_order_relaxed); }

    uint64_t takeWaitUs() {
        const uint64_t us = waitUs_;
        waitUs_ = 0;
        return us;
    }

    Stats takeStats() {
        Stats out;
        out.waits = waits_.exchange(0, std::memory_order_relaxed);
        out.raises = raises_.exchange(0, std::memory_order_relaxed);
        out.selfRestores = selfRestores_.exchange(0, std::memory_order_relaxed);
        out.gameRestores = gameRestores_.exchange(0, std::memory_order_relaxed);
        out.restoreFails = restoreFails_.exchange(0, std::memory_order_relaxed);
        out.maxWaitUs = maxWaitUs_;
        out.maxHolder = maxHolder_;
        maxWaitUs_ = 0;
        maxHolder_ = 0;
        return out;
    }

    bool unlocked() const { return owner_.load(std::memory_order_acquire) == 0 && depth_ == 0; }

    void lock() {
        const int me = Ops::threadId();
        if (owner_.load(std::memory_order_relaxed) == me) {
            ++depth_;
            return;
        }
        const int game = game_.load(std::memory_order_relaxed);
        if (me == game) {
            int expected = 0;
            if (owner_.compare_exchange_strong(expected, me,
                                               std::memory_order_acquire,
                                               std::memory_order_relaxed)) {
                depth_ = 1;
                return;
            }
            lockSlowGame(me);
            return;
        }
        if (!gameWaiting_.load(std::memory_order_acquire)) {
            int expected = 0;
            if (owner_.compare_exchange_strong(expected, me,
                                               std::memory_order_acquire,
                                               std::memory_order_relaxed)) {
                depth_ = 1;
                return;
            }
        }
        lockSlowOther(me);
    }

    void unlock() {
        if (--depth_ > 0) return;
        const int me = owner_.load(std::memory_order_relaxed);
        owner_.store(0, std::memory_order_seq_cst);
        if (gameWaiting_.load(std::memory_order_seq_cst)) {
            Ops::signalGame();
        } else if (otherWaiters_.load(std::memory_order_seq_cst) > 0) {
            Ops::signalOther();
        }
        if (raisedCount_.load(std::memory_order_seq_cst) > 0) lowerMyself(me);
    }

private:
    static constexpr uint64_t packRaised(int tid, int prio) {
        return (uint64_t(uint32_t(tid)) << 32) | uint64_t(uint32_t(prio));
    }
    static constexpr int unpackTid(uint64_t v) { return int(uint32_t(v >> 32)); }
    static constexpr int unpackPrio(uint64_t v) { return int(uint32_t(v)); }

    void lowerMyself(int me) {
        for (auto &slot : raised_) {
            const uint64_t r = slot.load(std::memory_order_acquire);
            if (!r || unpackTid(r) != me) continue;
            const int rc = Ops::setPriority(0, unpackPrio(r));
            slot.store(0, std::memory_order_release);
            raisedCount_.fetch_sub(1, std::memory_order_seq_cst);
            if (rc >= 0) selfRestores_.fetch_add(1, std::memory_order_relaxed);
            else restoreFails_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }

    void raiseHolder(int holder, int me) {
        if (!holder || holder == me) return;
        // One thread at a time looks for a free place in raised_. The others
        // look again a millisecond later.
        if (raising_.exchange(1, std::memory_order_acq_rel)) return;
        raiseHolderAlone(holder);
        raising_.store(0, std::memory_order_release);
    }

    void raiseHolderAlone(int holder) {
        std::atomic<uint64_t> *place = nullptr;
        for (auto &slot : raised_) {
            const uint64_t r = slot.load(std::memory_order_acquire);
            if (r && unpackTid(r) == holder) {   // on record, but it may have been lowered since
                if (Ops::getPriority(holder) > kRaisedPriority) Ops::setPriority(holder, kRaisedPriority);
                return;
            }
            if (r && Ops::getPriority(unpackTid(r)) < 0) {   // that thread has ended
                slot.store(0, std::memory_order_release);
                raisedCount_.fetch_sub(1, std::memory_order_seq_cst);
            }
            if (!place && !slot.load(std::memory_order_acquire)) place = &slot;
        }
        if (!place) return;
        const int prio = Ops::getPriority(holder);
        if (prio <= kRaisedPriority) return;
        if (Ops::setPriority(holder, kRaisedPriority) < 0) return;
        raises_.fetch_add(1, std::memory_order_relaxed);
        // The record comes after the raise: an unlock in between leaves it for
        // that thread's next unlock.
        place->store(packRaised(holder, prio), std::memory_order_release);
        raisedCount_.fetch_add(1, std::memory_order_seq_cst);
        // Too late, it has let go already: try to lower it from here. The
        // record stays, for when this does not take.
        if (owner_.load(std::memory_order_seq_cst) != holder) {
            Ops::setPriority(holder, prio);
            gameRestores_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void lockSlowGame(int me) {
        const uint64_t t0 = Ops::nowUs();
        int firstHolder = 0;
        gameWaiting_.store(1, std::memory_order_seq_cst);
        for (;;) {
            int expected = 0;
            if (owner_.compare_exchange_strong(expected, me,
                                               std::memory_order_seq_cst,
                                               std::memory_order_acquire)) {
                depth_ = 1;
                break;
            }
            if (!firstHolder && expected) firstHolder = expected;
            const bool patient = Ops::nowUs() - t0 < kPatienceUs;
            if (!patient) raiseHolder(expected, me);
            Ops::waitGame(patient ? kPatienceUs : 1000);
        }
        gameWaiting_.store(0, std::memory_order_seq_cst);
        const uint64_t elapsed = Ops::nowUs() - t0;
        waitUs_ += elapsed;
        waits_.fetch_add(1, std::memory_order_relaxed);
        if (elapsed > maxWaitUs_) {
            maxWaitUs_ = elapsed;
            maxHolder_ = firstHolder;
        }
    }

    void lockSlowOther(int me) {
        const bool raises = game_.load(std::memory_order_relaxed) &&
                            Ops::getPriority(me) <= kRaisingPriority;
        const uint64_t t0 = raises ? Ops::nowUs() : 0;
        otherWaiters_.fetch_add(1, std::memory_order_seq_cst);
        for (;;) {
            if (!gameWaiting_.load(std::memory_order_seq_cst)) {
                int expected = 0;
                if (owner_.compare_exchange_strong(expected, me,
                                                   std::memory_order_seq_cst,
                                                   std::memory_order_relaxed)) {
                    depth_ = 1;
                    break;
                }
            }
            const bool patient = raises && Ops::nowUs() - t0 < kPatienceUs;
            if (raises && !patient) raiseHolder(owner_.load(std::memory_order_acquire), me);
            Ops::waitOther(patient ? kPatienceUs : 1000);
        }
        otherWaiters_.fetch_sub(1, std::memory_order_seq_cst);
    }

    std::atomic<int> owner_{0};
    int depth_{0};
    std::atomic<int> game_{0};
    std::atomic<int> gameWaiting_{0};
    std::atomic<int> otherWaiters_{0};
    std::atomic<uint64_t> raised_[8]{};      // who is raised, and from what priority
    std::atomic<int> raisedCount_{0};
    std::atomic<int> raising_{0};
    uint64_t waitUs_{0};
    uint64_t maxWaitUs_{0};
    int maxHolder_{0};
    std::atomic<uint32_t> waits_{0};
    std::atomic<uint32_t> raises_{0};
    std::atomic<uint32_t> selfRestores_{0};
    std::atomic<uint32_t> gameRestores_{0};
    std::atomic<uint32_t> restoreFails_{0};
};

} // namespace malloc_lock

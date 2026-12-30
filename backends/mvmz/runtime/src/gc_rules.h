// When the runtime collects script garbage because memory is short, and how.
//
// A full collection stops an MV game with a big heap for 3-4.5 s on the Vita;
// marking in small steps costs a share of each frame instead. Karryn's Prison
// stood still for 60 of 300 s in battles: collections were forced for low
// graphics memory and freed no pictures, one after another, each waiting for
// its marking to end. So:
//  - memory that is only short starts marking in steps, and never waits;
//  - the game stops only when memory is nearly out, or an allocation failed;
//  - before a scene change, that is when the scene would end up there: how much
//    room a change takes is remembered per kind. In 626 changes measured on
//    the Vita it was 8 MB in the middle, 26 MB at the 95th percentile, and up
//    to 81 MB (map to battle in Demons Roots). Only what it takes in its first
//    seconds counts: Karryn's Prison used up 34 MB in the first 10 s of a
//    battle, 10 MB of them at its start, and then stood still for 2.1 s before
//    the next battle, with 41 MB left, for 3 MB. Marking in steps, started at
//    the change, has the time for the rest;
//  - a stop that gave back little is not repeated while about as much is left;
//  - after a collection that found little, the next one waits until canvases
//    were made that can have died since;
//  - with no memory left, a stop that did not help is followed by another for the
//    same reason only after a wait that doubles, or with enough new garbage. (With
//    2 s per stop and a look at memory every 2 s, each one came before the last was
//    judged: 340 in one run, on almost every frame, for nothing.)
// No engine or Vita code here: tests/test_gc_rules.cpp runs it on a PC.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace gc_rules {

struct Memory {
    size_t room = 0;          // newlib and kernel memory left
    size_t newlib = 0;        // newlib alone
    size_t outside = SIZE_MAX;   // kernel memory left alone, nothing set aside
    unsigned vramFreeKb = 0;
    unsigned heapTextures = 0;   // textures that did not fit in graphics memory
    unsigned canvases = 0;
    size_t script = 0;           // script memory in use, garbage included
};

// Kind of a scene change, from its name ("Scene_Map>Scene_Battle"). Never 0.
inline uint32_t sceneKind(const char *name) {
    uint32_t h = 2166136261u;
    for (; name && *name; ++name) h = (h ^ (uint8_t)*name) * 16777619u;
    return h ? h : 1;
}

// Saved: an allocation was refused, and the cheap ways have made up for it.
// ReserveGone: they have not; the next one refused ends the game.
// LastChance: a thread waits for memory and ends the game without it.
// Limit: V8 is near its limit for script memory.
enum class Why { Poll, Scene, AllocFailed, Saved, ReserveGone, LastChance, Limit };
enum class Act { None, Steps, Stop };

constexpr size_t MB = 1024 * 1024;

constexpr size_t kLeastRoom = 12 * MB;
constexpr size_t kUnknownDrop = 14 * MB;
constexpr uint64_t kSoonUs = 5000000;   // the first seconds of a scene

inline bool nearlyOut(const Memory &m) { return m.room < kLeastRoom || m.newlib < 6 * MB; }

// V8's heap grows by 4.25 MB from the memory outside newlib and leaves 4 MB of
// it, so here it can do so twice at most. It then borrows from newlib
// (platform-vita.cc), so this is no reason to stop the game, but one to collect
// in steps: room alone hid it (70 MB, all of it in newlib).
inline bool outsideShort(const Memory &m) { return m.outside < 14 * MB; }

inline bool graphicsShort(const Memory &m) {
    return m.vramFreeKb < 8 * 1024 || (m.heapTextures > 0 && m.vramFreeKb < 16 * 1024);
}

// A collection open during play costs a third of the frames for 8 to 14 s, so
// with this much left nothing starts one: Termina drew 36 instead of 55 frames
// a second on map 16, with 107 MB free, for a single canvas.
inline bool roomy(const Memory &m) {
    return m.room >= 72 * MB && m.newlib >= 28 * MB && m.outside >= 32 * MB;
}

// V8 may let the script heap grow further before its next clean-up. That lasts
// until the one after, so more must be left: a map or two is loaded meanwhile.
inline bool mayGrow(const Memory &m) {
    return roomy(m) && m.room >= 96 * MB && m.outside >= 64 * MB;
}

// How far, in percent (0: as V8 decides). With 60, one in three visits of
// Termina's map 38 still had a clean-up, with 141 MB left (45 instead of 57
// frames a second); 0.7.5 let the heap get larger. So it may double when that
// still leaves 40 MB outside newlib.
inline int growPercent(const Memory &m, size_t scriptHeap, bool less = false) {
    if (!mayGrow(m)) return 0;
    return !less && m.outside >= scriptHeap + 40 * MB ? 100 : 60;
}

// early: --hrpg-early-cleanups. Low graphics memory alone is a reason only when
// so many canvases are held that dead ones may be among them.
inline bool isShort(const Memory &m, bool early = false) {
    return outsideShort(m) || m.room < 44 * MB || m.newlib < 20 * MB ||
        (graphicsShort(m) && (early || !roomy(m) || m.canvases >= 250)) ||
        (m.canvases >= 650 && m.room < 56 * MB) || m.canvases >= 900;
}

// So much is left that nothing decided at a scene change, here or in decide(),
// can turn on what cleaning up graphics memory gives back.
inline bool plenty(const Memory &m) {
    return m.room >= 96 * MB && m.newlib >= 40 * MB && !isShort(m, true);
}

class Rules {
public:
    static constexpr int64_t kNotJudged = INT64_MAX;
    bool shortRest = false;   // 5 s between collections, whatever is left
    bool oldSceneStop = false;   // stops for all a change took in 20 s
    bool early = false;          // collects for graphics memory alone, too
    bool repeats = false;        // ux0:/data/runtime_repeat_full_gc.flag: no waits between stops

    // What a stop found.
    struct Found {
        Why why = Why::Scene;
        int64_t script = 0, textures = 0;   // bytes it freed
        bool stillOut = false;              // memory is nearly out all the same
        uint32_t canvasesMade = 0;
        size_t scriptNow = 0;
    };

    // A collection ended: script memory it freed (kNotJudged: not known yet),
    // canvases and graphics memory it let go.
    void ended(uint64_t nowUs, int64_t freedBytes, int canvasesFreed, int64_t textureBytesFreed,
               uint32_t canvasesMade) {
        everEnded_ = true;
        endedUs_ = nowUs;
        roomAfter_ = 0;
        madeAtEnd_ = canvasesMade;
        foundLittle_ = freedBytes < (int64_t)(4 * MB) && canvasesFreed < 12 &&
            textureBytesFreed < (int64_t)(4 * MB);
    }

    // Nothing worth another collection can have died yet.
    bool pointless(uint64_t nowUs, uint32_t canvasesMade) const {
        return everEnded_ && foundLittle_ && canvasesMade - madeAtEnd_ < 40 &&
            nowUs - endedUs_ < 60000000;
    }

    // A scene change begins: room before the new scene makes anything (after a
    // collection, if there was one).
    void sceneStarted(uint32_t kind, size_t room, uint64_t nowUs) {
        finishScene();
        kind_ = kind;
        roomBefore_ = roomLowest_ = roomSoon_ = room;
        sceneUs_ = nowUs;
        seen_ = 0;
    }

    // Room read at any time; counts for the last scene change for 20 s.
    void roomSeen(size_t room, uint64_t nowUs) {
        if (!kind_) return;
        if (nowUs - sceneUs_ > 20000000) finishScene();
        else {
            if (room < roomLowest_) roomLowest_ = room;
            // Three looks at least: a scene can take long to load.
            if ((nowUs - sceneUs_ <= kSoonUs || seen_ < 3) && room < roomSoon_) roomSoon_ = room;
            ++seen_;
        }
    }

    // The game stood still for a collection: room before and after it.
    void stopped(uint64_t nowUs, size_t before, size_t after) { stopped(nowUs, before, after, Found()); }
    void stopped(uint64_t nowUs, size_t before, size_t after, const Found &f) {
        const bool noRoom = after < before + 6 * MB;
        stoppedUs_ = nowUs;
        roomAfterStop_ = noRoom ? after : 0;
        const bool foundLittle = noRoom && f.script < (int64_t)(4 * MB) && f.textures < (int64_t)(4 * MB);
        if (!repeats && foundLittle) {   // known at once, not three frames later
            everEnded_ = foundLittle_ = true;
            endedUs_ = nowUs;
            madeAtEnd_ = f.canvasesMade;
        }
        // Script memory it freed stays with V8: that does not end a shortage of room.
        const bool helped = !foundLittle && !(noRoom && f.stillOut);
        const int own = slot(f.why);
        for (int i = 0; i < kSlots; ++i) {
            Stops &s = stops_[i];
            if (helped) { s = Stops(); continue; }
            // One for a refused allocation says as much about the other reasons.
            if (i != own && own != kRefused) continue;
            if (i == own || !s.useless) ++s.useless;
            s.us = nowUs;
            s.room = after;
            s.script = f.scriptNow;
            s.made = f.canvasesMade;
        }
    }

    // Whether the game may stand still again for this reason.
    bool mayStop(Why why, const Memory &m, uint64_t nowUs, uint32_t canvasesMade) const {
        if (repeats || why == Why::LastChance) return true;
        const Stops &s = stops_[slot(why)];
        if (!s.useless) return true;
        const unsigned n = s.useless < 5 ? s.useless - 1 : 4;
        if (why == Why::ReserveGone) {   // 5 s to 80 s, and any garbage counts
            const uint64_t since = nowUs - stoppedUs_;
            return since >= (uint64_t)5000000 << n ||
                (since >= 5000000 && (m.script >= s.script + 4 * MB || canvasesMade - s.made >= 40));
        }
        const uint64_t rest = (uint64_t)15000000 << n;   // 15 s to 4 min
        if (nowUs - s.us >= rest) return true;
        // V8 gives 8 MB more each time it warns, three times at most.
        if (why == Why::Limit) return m.script >= s.script + 4 * MB;
        if (nowUs - s.us < rest / 4) return false;   // whatever the game throws away
        const unsigned more = n < 2 ? n : 2;
        return m.script >= s.script + ((8 * MB) << more) || m.room + ((8 * MB) << more) <= s.room ||
            canvasesMade - s.made >= 40u << n;
    }

    bool watchingScene() const { return kind_ != 0; }

    // Room this kind of change takes. The new scene makes its pictures at once,
    // before any marking could end.
    size_t expectedDrop(uint32_t kind) const {
        for (const Drop &d : drops_)
            if (d.kind == kind && kind) return d.bytes > kUnknownDrop ? d.bytes : kUnknownDrop;
        return kUnknownDrop;
    }

    // The part of it that goes in the first seconds.
    size_t expectedSoon(uint32_t kind) const {
        for (const Drop &d : drops_)
            if (d.kind == kind && kind) return d.soon > kUnknownDrop ? d.soon : kUnknownDrop;
        return kUnknownDrop;
    }

    Act decide(Why why, const Memory &m, bool marking, uint64_t nowUs, uint32_t canvasesMade,
               uint32_t kind = 0) {
        if (!roomAfter_) roomAfter_ = m.room;
        const bool useless = pointless(nowUs, canvasesMade);
        if (!repeats) {
            if (why == Why::Saved) why = nearlyOut(m) ? Why::AllocFailed : Why::Poll;
            const bool refused = why != Why::Poll && why != Why::Scene;
            if (refused) {
                if (mayStop(why, m, nowUs, canvasesMade)) return Act::Stop;
                return marking || useless ? Act::None : Act::Steps;
            }
        } else if (why != Why::Poll && why != Why::Scene) {
            why = Why::AllocFailed;
        }
        if (why == Why::AllocFailed && !useless) return Act::Stop;
        const bool scene = why == Why::Scene;
        const bool endsShort = scene && (m.room < kLeastRoom + expectedDrop(kind) || m.newlib < 9 * MB);
        const bool startsShort = scene && !stopWasUseless(nowUs, m.room) &&
            (m.room < kLeastRoom + expectedSoon(kind) || m.newlib < 9 * MB);
        if (!useless && (nearlyOut(m) || (oldSceneStop ? endsShort : startsShort)) &&
            ((scene && oldSceneStop) || mayStop(why, m, nowUs, canvasesMade))) return Act::Stop;
        if (marking) return Act::None;
        if (why == Why::AllocFailed) return Act::Steps;
        if (useless) return Act::None;
        if (endsShort) return Act::Steps;
        // What died while the last one marked was kept: a little time in between.
        if ((isShort(m, early) || m.room < startEarlyBelow()) && (!everEnded_ || nowUs - endedUs_ >= restUs(m, canvasesMade))) return Act::Steps;
        return Act::None;
    }

    // Time for marking at once at a scene change, while the screen changes.
    uint64_t sceneBudgetUs(const Memory &m, uint32_t kind) const {
        return oldSceneStop || m.newlib < 14 * MB || m.room < kLeastRoom + expectedSoon(kind) + 8 * MB
            ? 250000 : 100000;
    }

    // Time per frame for marking, from what the frame took: more when memory
    // is short, so that it ends before memory does.
    static uint64_t stepBudgetUs(uint64_t frameUs, bool shortOfRoom) {
        const uint64_t share = shortOfRoom ? frameUs / 4 : frameUs / 6;
        const uint64_t most = shortOfRoom ? 25000 : 15000;
        return share < 1500 ? 1500 : share > most ? most : share;
    }

    // While a new scene waits for its pictures the script has next to nothing to
    // do. V8 started collecting by itself soon after, in the first frames of the
    // new map, and Termina's map 38 paid for it during a whole visit. So when
    // the script heap grew about as much as V8 lets it, collect while waiting.
    static bool worthWhileWaiting(int64_t usedNow, int64_t usedAfterLast) {
        const int64_t grown = usedNow - usedAfterLast;
        return usedAfterLast > 0 && grown >= (int64_t)(5 * MB) && grown >= usedAfterLast / 8;
    }

    // Time for marking in a frame of a waiting scene: what is left of 16.7 ms,
    // less a margin for the last step, which runs over.
    static uint64_t waitingBudgetUs(uint64_t frameUs) {
        return frameUs >= 11000 ? 0 : 11000 - frameUs;
    }

private:
    // Marking costs a sixth of every frame for some 15 s. In a long battle with
    // 40 to 50 MB left, 5 s of rest meant two frames in three had to pay that,
    // for 5 to 10 MB each time. So rest longer, unless memory is short or was
    // used up since the last collection.
    uint64_t restUs(const Memory &m, uint32_t canvasesMade) const {
        const bool hurry = shortRest || m.room < 34 * MB || m.newlib < 16 * MB || m.vramFreeKb < 6 * 1024 ||
            m.room + 8 * MB <= roomAfter_ || canvasesMade - madeAtEnd_ >= 60;
        return hurry ? 5000000 : 20000000;
    }

    // What a stop did not find is still in use, unless memory went down since.
    bool stopWasUseless(uint64_t nowUs, size_t room) const {
        return roomAfterStop_ && nowUs - stoppedUs_ < 300000000 && room + 8 * MB > roomAfterStop_;
    }

    // Stops for one reason that did not help, since one that did.
    struct Stops {
        unsigned useless = 0;
        uint64_t us = 0;
        size_t room = 0, script = 0;   // after the last one
        uint32_t made = 0;
    };
    static constexpr int kRefused = 2, kSlots = 4;
    static int slot(Why why) {
        return why == Why::Poll ? 0 : why == Why::Scene ? 1 : why == Why::Limit ? 3 : kRefused;
    }
    Stops stops_[kSlots];

    struct Drop { uint32_t kind = 0; size_t bytes = 0, soon = 0; };

    void finishScene() {
        if (!kind_) return;
        const size_t drop = roomBefore_ - roomLowest_;
        Drop *slot = nullptr;
        for (Drop &d : drops_)
            if (d.kind == kind_) slot = &d;
        if (!slot) {
            slot = &drops_[next_++ % kKinds];
            *slot = Drop{kind_, 0, 0};
        }
        // The larger of this one and most of the last: maps differ.
        const size_t faded = slot->bytes / 4 * 3;
        slot->bytes = drop > faded ? drop : faded;
        const size_t soon = roomBefore_ - roomSoon_, fadedSoon = slot->soon / 4 * 3;
        slot->soon = soon > fadedSoon ? soon : fadedSoon;
        kind_ = 0;
    }

    // Marking takes a while: begin it well before the biggest change seen would
    // have to stop the game. Not above 72 MB, or it would run all the time.
    size_t startEarlyBelow() const {
        size_t most = 0;
        for (const Drop &d : drops_)
            if (d.bytes > most) most = d.bytes;
        const size_t below = most + 24 * MB;
        return below < 72 * MB ? below : 72 * MB;
    }

    static constexpr unsigned kKinds = 16;
    Drop drops_[kKinds];
    unsigned next_ = 0;
    uint32_t kind_ = 0;
    size_t roomBefore_ = 0, roomLowest_ = 0, roomSoon_ = 0;
    unsigned seen_ = 0;
    uint64_t stoppedUs_ = 0;
    size_t roomAfterStop_ = 0;   // 0: the last stop helped, or there was none
    uint64_t sceneUs_ = 0;
    bool everEnded_ = false, foundLittle_ = false;
    uint64_t endedUs_ = 0;
    uint32_t madeAtEnd_ = 0;
    size_t roomAfter_ = 0;    // at the first check after the last collection
};

// After a frame in which an allocation was refused. True: the reserve is still
// missing. E: void freeCheap()       copies of pictures, idle textures, caches
//             bool waiters()         a thread waits for memory; it asks every 10 ms
//             void tick()            10 ms pass
//             bool rearm()           the reserve is back
//             void collect(Why)      as decide() says
//             void done()            tells the waiting threads
template <class E>
bool afterRefusal(E &e, bool reserveWasMissing, bool repeats) {
    e.freeCheap();
    if (repeats) {
        e.collect(Why::AllocFailed);
    } else {
        // A waiting thread gets the first try at what this freed.
        bool waits = e.waiters();
        for (int i = 0; waits && i < 4; ++i) {
            e.tick();
            waits = e.waiters();
        }
        e.collect(waits ? Why::LastChance : e.rearm() ? Why::Saved
                  : reserveWasMissing ? Why::AllocFailed : Why::ReserveGone);
    }
    const bool waits = e.waiters();
    e.done();
    return waits || !e.rearm();
}

}  // namespace gc_rules

#pragma once
// A picture did not decode on the main thread. When memory was the reason, the
// ways to still get it, cheapest first. A full collection stops the game for
// 3-4 s on the Vita; it used to be the first thing tried, every time, and the
// picture was gone when it did not help.
#include <cstdint>

namespace picture_rescue {

enum class Got { Damaged, Strips, Whole, Kept, Nothing };

// When a full collection may be tried for a picture. One that did not help is
// not repeated for a minute.
struct Collections {
    static constexpr uint64_t kAfterHelp = 10000000u, kAfterNone = 60000000u;
    uint64_t next = 0;
    bool due(uint64_t nowUs) const { return nowUs >= next; }
    void done(uint64_t nowUs, bool helped) { next = nowUs + (helped ? kAfterHelp : kAfterNone); }
};

// E: bool noMemory()   the last try failed for lack of memory
//    bool strips()     16-bit, a few rows at a time: half the memory
//    bool whole()      the usual way
//    void freeCheap()  copies, caches, textures that were given up
//    void collect()    full collection
//    bool keep()       keep the file; the picture is made when it is drawn
//    uint64_t now()    microseconds
template <class E>
Got get(E &e, Collections &collections, bool &collected) {
    collected = false;
    if (!e.noMemory()) return Got::Damaged;
    if (e.strips()) return Got::Strips;
    e.freeCheap();
    if (e.strips()) return Got::Strips;
    if (e.whole()) return Got::Whole;
    if (!e.noMemory()) return Got::Damaged;
    if (collections.due(e.now())) {
        e.collect();
        collected = true;
        const Got got = e.strips() ? Got::Strips : e.whole() ? Got::Whole : Got::Nothing;
        collections.done(e.now(), got != Got::Nothing);
        if (got != Got::Nothing) return got;
    }
    return e.keep() ? Got::Kept : Got::Nothing;
}

inline const char *name(Got got) {
    switch (got) {
    case Got::Strips: return "made in strips";
    case Got::Whole: return "made after freeing";
    case Got::Kept: return "file kept, tried again when drawn";
    case Got::Damaged: return "the file is damaged";
    default: return "MISSING";
    }
}

}  // namespace picture_rescue

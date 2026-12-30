// The moments of a Karryn's Prison run on the Vita (karrynsteps1, 2026-12-24)
// at which the old rules stopped the game, and what gc_rules.h does there.
#include "../src/gc_rules.h"
#include <cstdio>
#include <cstdlib>
using namespace gc_rules;

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static Memory mem(size_t room, size_t nl, unsigned vram, unsigned heapTex, unsigned canvases) {
    Memory m;
    m.room = room * MB; m.newlib = nl * MB; m.vramFreeKb = vram * 1024;
    m.heapTextures = heapTex; m.canvases = canvases;
    return m;
}
static const uint64_t S = 1000000;

// The frame loop with no memory left, as in the emulator run kp-full (4 MB free,
// 2.04 s per clean-up, frames of 28 ms), for `seconds` of play. A clean-up finds
// nothing. How often did the game stand still?
struct Game {
    Rules r;
    uint64_t now = 10 * S, lastPoll = 0;
    uint32_t made = 76;
    int frame = 0, judge = -1, stops = 0;
    size_t script = 16 * MB, kept = 16 * MB;
    Memory memory() const {
        Memory m = mem(4, 4, 0, 6, 76);
        m.outside = 0;
        m.script = script;
        return m;
    }
    void ask(Why why, uint32_t kind = 0) {
        if (r.decide(why, memory(), false, now, made, kind) != Act::Stop) return;
        ++stops;
        now += 2040000;
        script = kept;
        judge = frame + 3;
        r.ended(now, Rules::kNotJudged, 0, 0, made);
        Rules::Found f;
        f.why = why;
        f.stillOut = true;
        f.canvasesMade = made;
        f.scriptNow = script;
        r.stopped(now, 4 * MB, 4 * MB, f);
    }
    void next() {
        ++frame;
        now += 28000;
        if (judge == frame) {
            r.ended(now, 0, 0, 0, made);
            judge = -1;
        }
    }
};
// Runs a game for `seconds`; each(game) is one frame's requests.
template <class F> static Game play(bool repeats, unsigned seconds, F each) {
    Game g;
    g.r.repeats = repeats;
    while (g.now < (10 + seconds) * S) {
        g.next();
        each(g);
    }
    return g;
}

// Frames in which an allocation was refused.
struct Refusals {
    Game &g;
    int waiting = 0;        // looks until the waiting thread has its memory; -1: never
    bool reserve = false;   // whether it can be taken back
    int cleanups = 0;
    Why asked = Why::Poll;
    void freeCheap() {}
    bool waiters() { return waiting != 0; }
    void tick() { if (waiting > 0) --waiting; }
    bool rearm() { return reserve; }
    void collect(Why w) { g.ask(asked = w); }
    void done() { ++cleanups; }
};

int main() {
    // Every one of these stopped the game for 1.1 to 4.4 s.
    const Memory stops[] = {
        mem(26, 9, 2, 15, 289), mem(36, 13, 2, 21, 321), mem(26, 16, 4, 22, 290), mem(39, 13, 3, 21, 330),
        mem(18, 12, 9, 30, 274), mem(20, 12, 6, 29, 296), mem(36, 19, 3, 30, 306), mem(16, 15, 3, 35, 307),
        mem(19, 14, 2, 45, 318), mem(24, 16, 11, 48, 318)};
    for (const Memory &m : stops) {
        Rules r;
        CHECK(r.decide(Why::Poll, m, false, 10 * S, 500) == Act::Steps);
        CHECK(r.decide(Why::Poll, m, true, 10 * S, 500) == Act::None);
    }
    const Memory scenes[] = {mem(36, 17, 13, 0, 577), mem(42, 12, 9, 21, 248), mem(37, 13, 4, 30, 292),
                             mem(27, 15, 4, 46, 325), mem(47, 21, 14, 49, 302)};
    // (No change of this kind seen yet: 14 MB, so a stop under 26 MB.)
    for (const Memory &m : scenes) CHECK(Rules().decide(Why::Scene, m, false, 10 * S, 500) == Act::Steps);
    // Plenty of memory: nothing.
    CHECK(Rules().decide(Why::Scene, mem(131, 47, 18, 0, 55), false, 10 * S, 55) == Act::None);
    // Nearly out: stops, marking or not.
    CHECK(Rules().decide(Why::Poll, mem(11, 9, 20, 0, 90), true, 10 * S, 90) == Act::Stop);
    CHECK(Rules().decide(Why::Poll, mem(40, 5, 20, 0, 90), false, 10 * S, 90) == Act::Stop);
    CHECK(Rules().decide(Why::Scene, mem(24, 15, 20, 0, 90), false, 10 * S, 90) == Act::Stop);

    // 70 MB left, all of it inside newlib, where V8 did not look: the game ended
    // at the next page. Collects in steps, and does not stop the game for it.
    Memory lop = mem(70, 70, 20, 0, 34);
    lop.outside = 4 * MB;
    CHECK(Rules().decide(Why::Poll, lop, false, 10 * S, 34) == Act::Steps);
    CHECK(Rules().decide(Why::Scene, lop, false, 10 * S, 34) == Act::Steps);
    CHECK(Rules().decide(Why::Poll, lop, true, 10 * S, 34) == Act::None);
    {   // it stays so, and there is nothing to find: once a minute
        Rules p;
        p.ended(100 * S, 1 * MB, 0, 0, 34);
        CHECK(p.decide(Why::Poll, lop, false, 159 * S, 40) == Act::None);
        CHECK(p.decide(Why::Poll, lop, false, 161 * S, 40) == Act::Steps);
    }
    lop.outside = 22 * MB;   // the least in Karryn's Prison, build all11
    CHECK(Rules().decide(Why::Poll, lop, false, 10 * S, 34) == Act::None);

    // Live pictures hold the memory: after one that found nothing the next one
    // waits for 40 new canvases, or a minute, even when memory is nearly out.
    Rules r;
    r.ended(100 * S, 1 * MB, 0, 3 * MB, 1000);
    const Memory low = mem(19, 14, 2, 45, 318), out = mem(10, 9, 2, 45, 318);
    CHECK(r.decide(Why::Poll, low, false, 110 * S, 1010) == Act::None);
    CHECK(r.decide(Why::Poll, out, false, 110 * S, 1010) == Act::None);
    CHECK(r.decide(Why::AllocFailed, out, false, 110 * S, 1010) == Act::Stop);   // nothing stood still for it yet
    r.repeats = true;
    CHECK(r.decide(Why::AllocFailed, out, false, 110 * S, 1010) == Act::Steps);
    r.repeats = false;
    CHECK(r.decide(Why::Poll, low, false, 110 * S, 1040) == Act::Steps);
    CHECK(r.decide(Why::Poll, out, false, 110 * S, 1040) == Act::Stop);
    CHECK(r.decide(Why::Poll, low, false, 161 * S, 1010) == Act::Steps);
    // One that helped may be followed by the next, but not at once.
    r.ended(200 * S, 9 * MB, 0, 0, 1000);
    CHECK(r.decide(Why::Poll, low, false, 202 * S, 1001) == Act::None);
    CHECK(r.decide(Why::Poll, low, false, 206 * S, 1001) == Act::Steps);
    CHECK(r.decide(Why::AllocFailed, low, false, 202 * S, 1001) == Act::Stop);
    // With 40 to 50 MB left (Karryn's battles) the next one waits 20 s, unless
    // memory or canvases were used up since.
    for (int old = 0; old < 2; ++old) {
        Rules w;
        w.shortRest = old;
        const Memory some = mem(43, 25, 17, 17, 293);
        w.ended(400 * S, 9 * MB, 0, 0, 1000);
        CHECK(w.decide(Why::Poll, some, false, 402 * S, 1001) == Act::None);
        CHECK(w.decide(Why::Poll, some, false, 406 * S, 1001) == (old ? Act::Steps : Act::None));
        CHECK(w.decide(Why::Poll, mem(35, 25, 17, 17, 293), false, 406 * S, 1001) == Act::Steps);
        CHECK(w.decide(Why::Poll, mem(43, 15, 17, 17, 293), false, 406 * S, 1001) == Act::Steps);
        CHECK(w.decide(Why::Poll, mem(43, 25, 5, 17, 293), false, 406 * S, 1001) == Act::Steps);
        CHECK(w.decide(Why::Poll, some, false, 406 * S, 1060) == Act::Steps);
        CHECK(w.decide(Why::AllocFailed, some, false, 406 * S, 1001) == Act::Stop);
        CHECK(w.decide(Why::Poll, some, false, 421 * S, 1001) == Act::Steps);
    }
    // Canvases and graphics memory count as well, and one not judged yet.
    r.ended(300 * S, 0, 20, 0, 1000);
    CHECK(r.decide(Why::Poll, low, false, 306 * S, 1001) == Act::Steps);
    r.ended(300 * S, 0, 1, 15 * MB, 1000);
    CHECK(r.decide(Why::Poll, low, false, 306 * S, 1001) == Act::Steps);
    r.ended(300 * S, Rules::kNotJudged, 0, 0, 1000);
    CHECK(!r.pointless(301 * S, 1000));

    // What a kind of scene change took decides about the next one of that kind.
    Rules d;
    const uint32_t battle = sceneKind("Scene_Map>Scene_Battle"), menu = sceneKind("Scene_Map>Scene_Menu");
    CHECK(battle != menu && battle && sceneKind(""));
    const auto at = [](size_t room) { return mem(room, 40, 40, 0, 90); };
    CHECK(d.decide(Why::Scene, at(60), false, 1 * S, 0, battle) == Act::None);
    d.sceneStarted(battle, 128 * MB, 10 * S);          // Demons Roots, roots1
    CHECK(d.watchingScene());
    d.roomSeen(47 * MB, 14 * S);
    d.roomSeen(60 * MB, 18 * S);
    d.roomSeen(5 * MB, 31 * S);                        // too late to be the change's
    CHECK(!d.watchingScene());
    CHECK(d.expectedDrop(battle) == 81 * MB && d.expectedDrop(menu) == kUnknownDrop);
    CHECK(d.decide(Why::Scene, at(97), false, 40 * S, 0, battle) == Act::None);
    CHECK(d.decide(Why::Scene, at(92), false, 40 * S, 0, battle) == Act::Stop);
    CHECK(d.decide(Why::Scene, at(92), false, 40 * S, 0, menu) == Act::None);
    CHECK(d.decide(Why::Poll, at(71), false, 40 * S, 0) == Act::Steps);   // before it is needed
    CHECK(d.decide(Why::Poll, at(73), false, 40 * S, 0) == Act::None);
    d.sceneStarted(battle, 90 * MB, 50 * S);           // a small one: fades slowly
    d.roomSeen(85 * MB, 51 * S);
    d.sceneStarted(menu, 85 * MB, 55 * S);
    CHECK(d.expectedDrop(battle) < 61 * MB && d.expectedDrop(battle) > 60 * MB);
    for (int i = 0; i < 40; ++i) {                     // more kinds than it remembers
        char name[16];
        snprintf(name, sizeof name, "a>%d", i);
        d.sceneStarted(sceneKind(name), 50 * MB, (60 + i) * S);
    }
    CHECK(d.expectedDrop(battle) == kUnknownDrop);

    // With plenty left, freeing pictures first or later decides the same.
    {
        Memory m = at(96);
        m.newlib = 40 * MB;
        m.vramFreeKb = 9 * 1024;
        CHECK(plenty(m));
        Memory after = m;
        after.vramFreeKb += 30 * 1024;
        Rules r;
        r.sceneStarted(battle, 100 * MB, 1 * S);
        r.roomSeen(20 * MB, 2 * S);                    // remembers a change that takes 80 MB
        CHECK(r.decide(Why::Scene, m, false, 30 * S, 0, menu) ==
              r.decide(Why::Scene, after, false, 30 * S, 0, menu));
        CHECK(r.decide(Why::Scene, m, false, 30 * S, 0, menu) == Act::None);
        m.vramFreeKb = 7 * 1024;
        CHECK(!plenty(m));
        CHECK(!plenty(at(95)));
    }

    // Karryn's Prison, build all16 (karryn-all16, 2026-12-27): the three battles,
    // the room left after each start, and what each rule does at them.
    for (int old = 0; old < 2; ++old) {
        Rules k;
        k.oldSceneStop = old;
        const auto left = [](size_t room, size_t nl, unsigned vram, unsigned tex, unsigned canvases) {
            Memory m = mem(room, nl, vram, tex, canvases);
            m.outside = (room - nl + 10) * MB;
            return m;
        };
        CHECK(k.decide(Why::Scene, left(66, 37, 18, 0, 411), false, 154 * S, 411, battle) == Act::None);
        k.sceneStarted(battle, 66 * MB, 154 * S);
        k.roomSeen(56 * MB, 157 * S);                  // the battle is there
        k.roomSeen(54 * MB, 158 * S);
        k.roomSeen(50 * MB, 159 * S);
        k.roomSeen(32 * MB, 170 * S);                  // the least, in the fight
        const uint32_t map = sceneKind("Scene_Battle>Scene_Map");
        k.sceneStarted(map, 47 * MB, 320 * S);         // marking since frame 9970
        k.roomSeen(41 * MB, 322 * S);
        CHECK(k.expectedDrop(battle) == 34 * MB && k.expectedSoon(battle) == 16 * MB);
        const Memory second = left(41, 19, 20, 2, 409);
        CHECK(k.decide(Why::Scene, second, true, 326 * S, 700, battle) == (old ? Act::Stop : Act::None));
        CHECK(k.decide(Why::Scene, second, false, 326 * S, 700, battle) == (old ? Act::Stop : Act::Steps));
        CHECK(k.sceneBudgetUs(second, battle) == (old ? 250000 : 100000));
        k.sceneStarted(battle, 41 * MB, 326 * S);
        k.roomSeen(43 * MB, 330 * S);
        const Memory third = left(50, 19, 20, 6, 378);
        CHECK(k.decide(Why::Scene, third, true, 387 * S, 900, battle) == Act::None);
        // Too little for the first seconds, or nearly out: both stop.
        CHECK(k.decide(Why::Scene, left(25, 15, 20, 2, 409), true, 387 * S, 900, battle) == Act::Stop);
        CHECK(k.decide(Why::Scene, left(41, 8, 20, 2, 409), true, 387 * S, 900, battle) == Act::Stop);
        CHECK(k.decide(Why::Poll, left(11, 9, 20, 2, 409), true, 387 * S, 900) == Act::Stop);
        CHECK(k.decide(Why::AllocFailed, second, true, 387 * S, 900) == Act::Stop);
        // A stop that gave back 3 MB: not again with as much left ...
        k.stopped(400 * S, 22 * MB, 25 * MB);
        const Memory low2 = left(24, 15, 20, 2, 409);
        CHECK(k.decide(Why::Scene, low2, false, 410 * S, 900, battle) == (old ? Act::Stop : Act::Steps));
        CHECK(k.decide(Why::Scene, low2, true, 410 * S, 900, battle) == (old ? Act::Stop : Act::None));
        // ... but with less, nearly out, after an allocation failed, or later.
        CHECK(k.decide(Why::Scene, left(17, 15, 20, 2, 409), true, 410 * S, 900, battle) == Act::Stop);
        CHECK(k.decide(Why::Scene, left(11, 10, 20, 2, 409), true, 410 * S, 900, battle) == Act::Stop);
        CHECK(k.decide(Why::AllocFailed, low2, true, 410 * S, 900) == Act::Stop);
        CHECK(k.decide(Why::Scene, low2, true, 701 * S, 900, battle) == Act::Stop);
        k.stopped(800 * S, 22 * MB, 34 * MB);          // one that helped
        CHECK(k.decide(Why::Scene, low2, true, 810 * S, 900, battle) == Act::Stop);
    }
    {   // A scene that loads for longer than the first seconds: still counted.
        Rules l;
        l.sceneStarted(battle, 100 * MB, 10 * S);
        l.roomSeen(99 * MB, 17 * S);
        l.roomSeen(60 * MB, 18 * S);
        l.sceneStarted(menu, 60 * MB, 40 * S);
        CHECK(l.expectedSoon(battle) == 40 * MB);
        CHECK(l.decide(Why::Scene, at(51), true, 50 * S, 0, battle) == Act::Stop);
    }

    // A scene that waits: Termina had 40.9 MB left and 47 to 48 MB in use.
    CHECK(Rules::worthWhileWaiting(47 * MB, 41 * MB));
    CHECK(!Rules::worthWhileWaiting(44 * MB, 41 * MB));
    CHECK(!Rules::worthWhileWaiting(66 * MB, 60 * MB));   // an eighth, for a big one
    CHECK(!Rules::worthWhileWaiting(47 * MB, 0));         // none yet: V8 knows best
    CHECK(!Rules::worthWhileWaiting(30 * MB, 41 * MB));
    CHECK(Rules::waitingBudgetUs(2000) == 9000);
    CHECK(Rules::waitingBudgetUs(11000) == 0 && Rules::waitingBudgetUs(20000) == 0);

    // Termina, map 16 (map-a23-1 and -2, 2026-12-27): low graphics memory, 107 and
    // 116 MB left. It collected for 13 s and got one canvas and none.
    for (int early = 0; early < 2; ++early) {
        Rules t;
        t.early = early;
        Memory m16 = mem(107, 51, 8, 2, 81);
        m16.outside = 66 * MB;
        CHECK(roomy(m16) && !plenty(m16));
        const Act usual = early ? Act::Steps : Act::None;
        CHECK(t.decide(Why::Poll, m16, false, 60 * S, 200) == usual);
        CHECK(t.decide(Why::Scene, m16, false, 60 * S, 200) == usual);
        CHECK(t.decide(Why::AllocFailed, m16, false, 60 * S, 200) == Act::Stop);
        m16.canvases = 290;                            // as many as in Karryn's Prison
        CHECK(t.decide(Why::Poll, m16, false, 60 * S, 200) == Act::Steps);
        Memory less = mem(71, 51, 8, 2, 81);
        less.outside = 32 * MB;
        CHECK(!roomy(less) && t.decide(Why::Poll, less, false, 60 * S, 200) == Act::Steps);
        less = mem(107, 51, 8, 2, 81);
        less.outside = 31 * MB;                        // where V8's heap grows
        CHECK(!roomy(less));
        less.outside = 63 * MB;
        CHECK(roomy(less) && !mayGrow(less));
        less.outside = 64 * MB;
        CHECK(mayGrow(less));
        CHECK(growPercent(less, 24 * MB) == 100 && growPercent(less, 25 * MB) == 60);
        CHECK(growPercent(less, 24 * MB, true) == 60);
        less.outside = 63 * MB;
        CHECK(growPercent(less, 10 * MB) == 0);
    }

    // No memory left, and clean-ups that find nothing, for 700 s.
    const auto poll = [](Game &g) {
        if (g.now - g.lastPoll < 2 * S) return;
        g.lastPoll = g.now;
        g.ask(Why::Poll);
    };
    const auto xhr = [](Game &g) { if (g.frame % 30 == 0) g.ask(Why::Poll); };
    const auto scene = [](Game &g) { if (g.frame % 100 == 0) g.ask(Why::Scene, 7); };
    const auto failed = [](Game &g) { g.ask(Why::AllocFailed); };
    const auto limit = [](Game &g) { g.ask(Why::Limit); };
    const auto churn = [&](Game &g) { g.made += 2; g.script += MB / 8; poll(g); };
    const auto refused = [](Game &g) {      // the reserve goes, and comes back later
        if (g.frame % 10) return;
        Refusals e{g};
        CHECK(afterRefusal(e, false, g.r.repeats));
    };
    const auto all = [&](Game &g) { poll(g); xhr(g); scene(g); failed(g); limit(g); };
    const auto count = [&](const char *name, auto each, int most) {
        const int before = play(true, 700, each).stops, after = play(false, 700, each).stops;
        printf("%-34s before %3d, after %3d clean-ups in 700 s\n", name, before, after);
        CHECK(after >= 1 && after <= most);
        return before;
    };
    CHECK(count("memory check", poll, 6) > 300);
    count("many picture files", xhr, 6);
    count("scene change", scene, 8);
    CHECK(count("allocation refused, every frame", failed, 8) > 300);
    CHECK(count("script limit, every frame", limit, 8) > 300);
    count("memory check, much new garbage", churn, 30);
    count("reserve lost again and again", refused, 14);
    CHECK(count("all of them", all, 25) > 300);

    {   // One reason resting does not hold back another; a refused allocation holds all.
        Game g;
        g.ask(Why::Poll);
        g.now += S;
        g.ask(Why::Poll);
        CHECK(g.stops == 1);
        g.ask(Why::AllocFailed);
        CHECK(g.stops == 2);
        g.now += S;
        g.ask(Why::AllocFailed);
        g.ask(Why::Scene);
        g.ask(Why::Poll);
        CHECK(g.stops == 2);
        // Enough new garbage, or canvases that can have died.
        g.now += 4 * S;
        g.script += 7 * MB;
        CHECK(!g.r.mayStop(Why::AllocFailed, g.memory(), g.now, g.made));
        g.script += 1 * MB;
        CHECK(g.r.mayStop(Why::AllocFailed, g.memory(), g.now, g.made));
        g.script -= 8 * MB;
        CHECK(g.r.mayStop(Why::AllocFailed, g.memory(), g.now, g.made + 40));
        // One that helped ends every wait.
        CHECK(!g.r.mayStop(Why::AllocFailed, g.memory(), g.now, g.made));
        g.r.stopped(g.now, 4 * MB, 40 * MB);
        CHECK(g.r.mayStop(Why::AllocFailed, g.memory(), g.now, g.made));
        // Script memory it freed is no help when the room is still gone.
        Rules::Found f;
        f.why = Why::Poll;
        f.script = 5 * MB;
        f.stillOut = true;
        g.r.stopped(g.now, 4 * MB, 4 * MB, f);
        CHECK(!g.r.mayStop(Why::Poll, g.memory(), g.now, g.made));
        f.stillOut = false;
        g.r.stopped(g.now, 14 * MB, 14 * MB, f);
        CHECK(g.r.mayStop(Why::Poll, g.memory(), g.now, g.made));
    }
    {   // The last attempt before the game ends is always made.
        Game g;
        for (int i = 0; i < 5; ++i) { g.ask(Why::AllocFailed); g.now += S; }
        const int before = g.stops;
        Refusals e{g, -1};                     // a thread that ends the game without it
        CHECK(afterRefusal(e, true, false));
        CHECK(g.stops == before + 1 && e.asked == Why::LastChance && e.cleanups == 1);
        Refusals helped{g, 2, true};           // the cheap ways were enough for it
        CHECK(!afterRefusal(helped, true, false));
        CHECK(g.stops == before + 1 && helped.asked == Why::Saved && helped.cleanups == 1);
        g.now += 5 * S;
        g.script += 4 * MB;
        Refusals gone{g};                      // the next refusal would end the game
        CHECK(afterRefusal(gone, false, false));
        CHECK(g.stops == before + 2 && gone.asked == Why::ReserveGone);
        Refusals still{g};
        CHECK(afterRefusal(still, true, false));
        CHECK(g.stops == before + 2 && still.asked == Why::AllocFailed);
        // V8 warns after every 8 MB more: each time one, as before.
        for (int i = 0; i < 3; ++i) { g.kept = g.script += 8 * MB; g.now += S; g.ask(Why::Limit); }
        CHECK(g.stops == before + 5);
        // Saved cheaply, with memory left again: the game does not stop at all.
        CHECK(Rules().decide(Why::Saved, mem(40, 25, 20, 0, 90), false, 10 * S, 90) == Act::Steps);
        CHECK(Rules().decide(Why::Saved, mem(8, 4, 20, 0, 90), false, 10 * S, 90) == Act::Stop);
    }

    CHECK(Rules::stepBudgetUs(5000, false) == 1500);
    CHECK(Rules::stepBudgetUs(60000, false) == 10000);
    CHECK(Rules::stepBudgetUs(60000, true) == 15000);
    CHECK(Rules::stepBudgetUs(400000, true) == 25000);
    printf("ok\n");
}

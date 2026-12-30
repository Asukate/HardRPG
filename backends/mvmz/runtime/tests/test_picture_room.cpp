#undef NDEBUG
#include "picture_room.h"
#include <cassert>
#include <cstdio>
using namespace picture_room;
int main() {
    const uint64_t MB = 1u << 20;
    std::vector<Candidate> c = {
        {2 * MB, 50, false, 1}, {2 * MB, 10, false, 2}, {100, 1, false, 3}, {2 * MB, 90, true, 4}};
    assert((choose(c, 100 * MB, 9) == std::vector<size_t>{4, 2, 1, 3}));
    assert((choose(c, 3 * MB, 9) == std::vector<size_t>{4, 2}));
    assert((choose(c, 100 * MB, 1) == std::vector<size_t>{4}));
    assert(choose(c, 0, 9).empty());
    assert(choose({}, MB, 9).empty());

    Request r;
    assert(r.due() == 0 && !r.takeReady(5));
    r.ask(3 * MB); r.ask(MB);
    assert(r.due() == 3 * MB);
    r.retired(2, 100, 8);
    r.ask(MB);                                  // refused again meanwhile
    assert(r.due() == 0 && !r.takeReady(108));  // quarantine not over
    assert(r.takeReady(109) && !r.takeReady(110));
    assert(r.due() == MB);
    r.retired(0, 120, 8);                       // nothing to give: no early retry
    assert(!r.takeReady(500) && r.due() == 0);
    r.ask(MB); r.retired(1, 0xFFFFFFFCu, 8);    // frame counter wraps
    assert(!r.takeReady(0xFFFFFFFEu) && r.takeReady(5));

    LeftMap m;
    assert(!m.due(0, 5000) && !m.leftover(0, 5000));       // no map left yet
    m.changed(1000);
    assert(!m.due(4 * MB, 1599) && m.due(4 * MB, 1600));   // may go straight back
    assert(!m.due(16 * MB, 1600));                         // room enough
    assert(m.leftover(1000, 1600) && m.leftover(400, 1600) && m.leftover(1002, 1602));
    assert(!m.leftover(1003, 1700));                       // this map drew it
    assert(!m.leftover(1000, 1599));
    m.changed(0xFFFFFFF0u);                                // frame counter wraps
    assert(!m.due(MB, 100) && m.due(MB, 600) && m.leftover(0xFFFFFFEEu, 600) && !m.leftover(5, 700));
    assert(leavesMap("Scene_Map>Scene_Map") && !leavesMap("Scene_Map>Scene_Battle") &&
           !leavesMap("Scene_Menu>Scene_Map") && !leavesMap(nullptr));
    puts("picture_room ok");
}

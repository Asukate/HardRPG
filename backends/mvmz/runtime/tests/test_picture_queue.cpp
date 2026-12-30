// Read-ahead and hand-over limits of encrypted pictures (src/picture_queue.h).
#include "../src/picture_queue.h"
#include <cstdio>
using namespace picture_queue;
static int fails = 0;
static void check(bool ok, const char *what) { if (!ok) { ++fails; std::printf("FAIL %s\n", what); } }
int main() {
    check(readAhead(0) == 4, "nothing known yet: as before");
    check(readAhead(48 << 10) == 12, "small pictures: 12");
    check(readAhead(300 << 10) == 6, "300 KB: 6, within 2 MB");
    check(readAhead(2 << 20) == 4 && readAhead(9 << 20) == 4, "big pictures: as before");
    check(inPipeline(readAhead(9 << 20)) == 8, "big pictures: 8 in all, as before");
    size_t e = expected(0, 2 << 20);
    e = expected(e, 1000);
    check(readAhead(e) == 4, "one small picture after a big one changes nothing");
    for (int i = 0; i < 40; ++i) e = expected(e, 1000);
    check(readAhead(e) == 12, "a run of small ones does");
    check(expected(3, 0) <= 3, "never grows by itself");
    for (uint64_t us : {0u, 16667u, 33400u, 48000u})
        check(turn(us).pictures == 4 && turn(us).us == 6000u, "smooth frames: as before");
    check(turn(200000).pictures == 12 && turn(200000).us == 24000u, "200 ms frame: 24 ms");
    check(turn(80000).us == 10000u, "80 ms frame: 10 ms");
    check(turn(48001).us >= 6000u, "never less than before");
    std::printf("picture queue: %d failures\n", fails);
    return fails != 0;
}

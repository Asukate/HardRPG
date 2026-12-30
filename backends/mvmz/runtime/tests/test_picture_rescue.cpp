// The order of help for a picture that did not decode (src/picture_rescue.h).
#include "../src/picture_rescue.h"
#include <cstdio>
#include <string>

using picture_rescue::Got;
struct Fake {
    std::string log;
    bool memory = true, small = true, canKeep = true;
    int freed = 0, need = 9;          // 1 = freeing cheaply is enough, 2 = a collection
    uint64_t t = 0;
    bool noMemory() { return memory; }
    bool strips() { log += 's'; return small && freed >= need; }
    bool whole() { log += 'w'; return !small && freed >= need; }
    void freeCheap() { log += 'f'; if (freed < 1) freed = 1; }
    void collect() { log += 'G'; freed = 2; t += 3800000; }
    bool keep() { log += 'k'; return canKeep; }
    uint64_t now() { return t; }
};
static int fails = 0;
static void run(const char *what, Fake f, picture_rescue::Collections &c, Got want, const char *steps, uint64_t at = 1) {
    bool collected = false;
    f.t = at;
    const Got got = picture_rescue::get(f, c, collected);
    if (got != want || f.log != steps || collected != (f.log.find('G') != std::string::npos)) {
        ++fails;
        std::printf("FAIL %s: %s, steps %s, wanted %s\n", what, picture_rescue::name(got), f.log.c_str(), steps);
    }
}
int main() {
    picture_rescue::Collections c;
    Fake f;
    f.memory = false;
    run("a damaged file costs nothing", f, c, Got::Damaged, "");
    f = {}; f.need = 0;
    run("strips fit at once", f, c, Got::Strips, "s");
    f = {}; f.need = 1;
    run("copies freed", f, c, Got::Strips, "sfs");
    f = {}; f.need = 1; f.small = false;
    run("whole after copies", f, c, Got::Whole, "sfsw");
    f = {};
    run("nothing helps: one collection, then kept", f, c, Got::Kept, "sfswGswk");
    run("right after: no second collection", f, c, Got::Kept, "sfswk", 5000000);
    run("again after a minute", f, c, Got::Kept, "sfswGswk", 70000000);
    c = {};
    f = {}; f.need = 2;
    run("a collection helps", f, c, Got::Strips, "sfswGs");
    run("and again after 10 s", f, c, Got::Strips, "sfswGs", 14000000);
    c = {};
    f = {}; f.canKeep = false;
    run("nothing at all", f, c, Got::Nothing, "sfswGswk");
    std::printf("picture rescue: %d failures\n", fails);
    return fails != 0;
}

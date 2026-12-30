// A script asks for a buffer every frame and there is no memory for it: V8 ran four
// full collections each time. Dead buffers must still be found when they are there.
#include "quickjs.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" size_t hrpg_test_buffer_limit;
extern "C" std::atomic<size_t> hrpg_test_buffer_bytes;

int main(int argc, char **argv) {
    const bool off = argc > 1 && !strcmp(argv[1], "off");
    if (off) setenv("FH_REPEAT_FULL_GC", "1", 1);
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    // 1: it got one, 0: RangeError, -1: another error.
    const auto run = [&](const char *src) {
        JSValue v = JS_Eval(ctx, src, strlen(src), "t.js", JS_EVAL_TYPE_GLOBAL);
        int32_t n = -1;
        JS_ToInt32(ctx, &n, v);
        JS_FreeValue(ctx, v);
        return n;
    };
    run("function ask(mb){try{return new Uint8Array(mb*1048576).length?1:0}"
        "catch(e){return e instanceof RangeError?0:-1}};var kept=[];1");
    hrpg_test_buffer_limit = hrpg_test_buffer_bytes + (64u << 20);
    // Dead buffers fill the memory: one is needed, and a collection finds them.
    // (Fewer than those V8 collects for by itself.)
    if (run("for(var i=0;i<10;i++)new Uint8Array(6*1048576);ask(6)") != 1) return printf("dead buffers not found\n"), 1;
    // Live ones fill it. A game that then lets go of some gets its buffer at once.
    if (run("try{for(;;)kept.push(new Uint8Array(1048576))}catch(e){};kept.length=20;ask(8)") != 1)
        return printf("not found after letting go\n"), 1;
    // Nothing can be found.
    run("try{for(;;)kept.push(new Uint8Array(1048576))}catch(e){};1");
    const uint32_t before = JS_V8_FullGcCount(nullptr);
    for (int frame = 0; frame < 100; ++frame)
        if (run("ask(8)") != 0) return printf("frame %d: no RangeError\n", frame), 1;
    const unsigned ran = JS_V8_FullGcCount(nullptr) - before;
    printf("%u full collections for 100 refused buffers\n", ran);
    if (off ? ran < 300 : ran > 2) return 1;
    // Memory is back: so are the buffers.
    run("kept.length=0;1");
    JS_RunGC(rt);
    return run("ask(8)") == 1 ? 0 : 1;
}

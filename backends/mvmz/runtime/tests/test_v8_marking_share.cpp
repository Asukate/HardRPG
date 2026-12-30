// While V8 marks in steps, a frame that allocates much gives marking only its
// share of time (JS_V8_MarkingShare), and marking still ends between frames.
#include <algorithm>
#include "quickjs.h"
#include "v8_start_steps.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <chrono>
#include <cstdlib>
#include <thread>

extern "C" { extern uint64_t hrpg_v8_mark_us[3] __attribute__((weak)); }

static JSContext *ctx;
static int run(const std::string &src) {
    JSValue v = JS_Eval(ctx, src.c_str(), src.size(), "t.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) { printf("exception in: %.80s\n", src.c_str()); exit(2); }
    int n = 0;
    JS_ToInt32(ctx, &n, v);
    JS_FreeValue(ctx, v);
    return n;
}
static void endMarking() { for (int i = 0; i < 100000 && JS_V8_MarkingInSteps(); ++i) JS_V8_PumpTasksNow(2000); }

// Marking time inside the script of one frame that allocates about 40 MB.
// The frame is waitMs old by then: V8 wants to be done after 0.5 s and marks
// more per step the further it is behind.
static double frame(bool memoryShort, int waitMs) {
    endMarking();
    startSteps(ctx);
    if (!JS_V8_MarkingInSteps()) { printf("marking did not start\n"); exit(3); }
    JS_V8_MarkingShare(0, memoryShort);
    const uint64_t t = hrpg_v8_mark_us[1];
    std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
    run("(function(){var s=0;for(var i=0;i<700000;i++){var o={a:i,b:[i]};s+=o.b.length}return s})()");
    return (hrpg_v8_mark_us[1] - t) / 1000.0;
}

int main(int argc, char **argv) {
    const bool off = argc > 1 && !strcmp(argv[1], "off");
    JS_V8_SetFlags("--no-concurrent-marking --no-concurrent-sweeping --max-semi-space-size=2");
    if (off) JS_V8_SetFlags("--hrpg-mark-in-script");
    JSRuntime *rt = JS_NewRuntime();
    ctx = JS_NewContext(rt);
    if (!hrpg_v8_mark_us) { printf("this V8 library has no marking share\n"); return 77; }
    run("var keep=[];for(var i=0;i<1500000;i++)keep.push({i:i,n:[i,i+1]});0");
    // Wall time: a busy PC stretches a step or cuts it short. The best of a few.
    double share = 1e9, free = 0, later = 0;
    for (int i = 0; i < 6 && (i < 1 || (!off && share >= 5) || free < 7 || later < 7); ++i) {
        share = off ? std::max(share == 1e9 ? 0 : share, frame(false, 300)) : std::min(share, frame(false, 300));
        free = std::max(free, frame(true, 300));
        later = std::max(later, frame(false, 2100));
    }
    printf("marking inside a frame: %.1f ms, memory short %.1f ms, after 2 s of the frame %.1f ms\n", share, free, later);
    endMarking();
    const bool ended = !JS_V8_MarkingInSteps();
    const int bad = run("(function(){var b=0;for(var i=0;i<keep.length;i++){var k=keep[i];if(k.i!==i||k.n[0]!==i||k.n[1]!==i+1)b++}return b})()");
    printf("marking ended: %d, objects wrong: %d\n", ended, bad);
    if (!ended || bad) return 4;
    if (free < 7 || later < 7) return 5;            // nothing to tell apart
    return off ? (share > 7 ? 0 : 6) : (share < 5 ? 0 : 7);
}

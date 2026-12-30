// Compiled code left half-empty pages behind when functions died; a collection
// between frames, or one marked in steps, packs it and gives pages back.
#include "quickjs.h"
#include "v8_start_steps.h"
#include <v8.h>
#include <cstdio>
#include <cstring>
#include <string>

static unsigned pagesKb(unsigned *used) {
    v8::Isolate *iso = v8::Isolate::GetCurrent();
    for (size_t i = 0; i < iso->NumberOfHeapSpaces(); ++i) {
        v8::HeapSpaceStatistics sp;
        iso->GetHeapSpaceStatistics(&sp, i);
        if (!strcmp(sp.space_name(), "code_space")) {
            *used = sp.space_used_size() >> 10;
            return sp.space_size() >> 10;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *way = argc > 1 ? argv[1] : "forced";
    const bool old = !strcmp(way, "old");
    JS_V8_SetFlags("--always-sparkplug --no-parallel-compaction --no-concurrent-sweeping --no-concurrent-marking "
                   "--maglev-inline-api-calls --no-flush-bytecode");
    if (old) JS_V8_SetFlags("--hrpg-old-gc");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    auto run = [&](const char *src) {
        JSValue v = JS_Eval(ctx, src, strlen(src), "t.js", JS_EVAL_TYPE_GLOBAL);
        int n = -1;
        if (!JS_IsException(v)) JS_ToInt32(ctx, &n, v);
        JS_FreeValue(ctx, v);
        return n;
    };
    // The kept functions lie between the dead ones on every page.
    if (run("var keep=[];for(var i=0;i<6000;i++){var f=new Function('a','var s='+i+';for(var k=0;k<a;k++)"
            "s=(s*3+k)%'+(1000+i)+';if(s>5)s-=1;return s');f(3);if(i%4==0)keep.push(f)}f=null;keep.length") != 1500)
        return 2;
    const char *sum = "var t=0;for(var i=0;i<keep.length;i++)t=(t+keep[i](9))%1000003;t";
    const int want = run(sum);
    unsigned used0, used1;
    const unsigned before = pagesKb(&used0);
    // Pages are chosen by what the last sweep counted, so the first collection
    // finds the dead functions and the second packs the pages.
    for (int i = 0; i < 2; ++i) {
        if (!strcmp(way, "steps")) {
            startSteps(ctx);
            while (JS_V8_MarkingInSteps()) JS_V8_PumpTasksNow(2000);
        } else if (!strcmp(way, "early")) {
            startSteps(ctx);
            if (!JS_V8_FinishIncrementalGc()) return 6;
        } else JS_V8_RunGcBetweenFrames(rt);
        if (run(sum) != want) return 7;
    }
    const unsigned after = pagesKb(&used1);
    printf("%s: code pages %u -> %u KB, code %u -> %u KB\n", way, before, after, used0, used1);
    if (run(sum) != want) return 3;          // moved code still runs right
    JS_V8_RunGcBetweenFrames(rt);
    if (run(sum) != want) return 4;
    // A quarter of the code is left; whole 256 KB pages, some still filling.
    return after <= before / 2 + 256 ? 0 : 5;
}

// Optimized code that is not called any more is given back when the code window
// fills up; what is called again comes back without compiling, and only for the
// closure it was compiled for.
#include "quickjs.h"
#include "v8_start_steps.h"
#include <v8.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

extern "C" unsigned hrpg_v8_trial_functions __attribute__((weak));
extern "C" unsigned hrpg_v8_trial_returned __attribute__((weak));

static unsigned codeKb() {
    v8::Isolate *iso = v8::Isolate::GetCurrent();
    for (size_t i = 0; i < iso->NumberOfHeapSpaces(); ++i) {
        v8::HeapSpaceStatistics sp;
        iso->GetHeapSpaceStatistics(&sp, i);
        if (!strcmp(sp.space_name(), "code_space")) return sp.space_used_size() >> 10;
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *way = argc > 1 ? argv[1] : "forced";
    const bool off = !strcmp(way, "off");
    setenv("FH_CODE_RANGE_MB", "6", 1);
    setenv("FH_CODE_FASTER", "1000", 1);
    JS_V8_SetFlags("--no-parallel-compaction --no-concurrent-sweeping --no-concurrent-marking --no-parallel-marking "
                   "--no-flush-bytecode --flush-baseline-code --bytecode-old-age=3 --maglev --no-concurrent-recompilation "
                   "--invocation-count-for-feedback-allocation=2 --invocation-count-for-maglev=10 "
                   "--invocation-count-for-turbofan=60");
    if (off) JS_V8_SetFlags("--hrpg-keep-cold-code");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    auto run = [&](const char *src) {
        JSValue v = JS_Eval(ctx, src, strlen(src), "t.js", JS_EVAL_TYPE_GLOBAL);
        int n = -1;
        if (!JS_IsException(v)) JS_ToInt32(ctx, &n, v);
        JS_FreeValue(ctx, v);
        return n;
    };
    auto collect = [&]() {
        usleep(20000);   // trials are at least 10 ms apart here
        if (!strcmp(way, "steps")) {
            startSteps(ctx);
            while (JS_V8_MarkingInSteps()) JS_V8_PumpTasksNow(2000);
        } else JS_V8_RunGcBetweenFrames(rt);
    };
    // Every maker has its own code. Its closure reads k and counts in n, both in
    // its context, which optimized code of an only closure has built in.
    if (run("var makers=[],fs=[];for(var i=0;i<1400;i++){makers.push(new Function('k','var n=0;return function(a){"
            "var s=k+'+i+';for(var j=0;j<a;j++)s=(s*3+j+k)%'+(100003+i)+';if(a==7)n+=k;return s*8+n%8}'));"
            "fs.push(makers[i](1))}"
            "function heat(from,to){var t=0;for(var i=from;i<to;i++)for(var r=0;r<150;r++)t=(t+fs[i](9))%1000003;return t}"
            "function sum(a){var t=0;for(var i=0;i<1400;i++)t=(t*7+fs[i](a))%1000003;return t}"
            "heat(0,1400);1") != 1) return 2;
    const int want = run("sum(9)");
    const unsigned before = codeKb();
    collect();
    const unsigned tried = &hrpg_v8_trial_functions ? hrpg_v8_trial_functions : 0;
    if (off ? tried != 0 : tried < 300) { printf("%s: %u on trial\n", way, tried); return 3; }
    // A second closure of the same function, with other values, called first.
    const char *second = "var bad=0;for(var i=0;i<300;i++){var g=makers[i](5),h=makers[i](5);"
        "var ref=(function(k,i,a){var s=k+i;for(var j=0;j<a;j++)s=(s*3+j+k)%(100003+i);return s*8})(5,i,9);"
        "if(g(9)!==ref||h(9)!==ref)bad++;g(7);if(g(9)!==ref+5||h(9)!==ref)bad++}bad";
    if (run(second) != 0) { printf("%s: wrong closure\n", way); return 4; }
    // The next 300 are called again and get their code back; the rest is not.
    run("var t=0;for(var i=300;i<600;i++)t+=fs[i](9);1");
    const unsigned back = &hrpg_v8_trial_returned ? hrpg_v8_trial_returned : 0;
    if (off ? back != 0 : back < 100) { printf("%s: %u came back\n", way, back); return 5; }
    run("g=h=null;1");
    for (int i = 0; i < 3; ++i) { run("heat(300,600)"); collect(); }
    const unsigned after = codeKb();
    printf("%s: %u on trial, %u came back, code %u -> %u KB\n", way, tried, back, before, after);
    if (run("sum(9)") != want) return 6;
    if (run("heat(0,1400);sum(9)") != want) return 7;
    for (int i = 0; i < 6; ++i) {     // over and over, with code moving
        run("heat((Math.random()*600)|0,1400)");
        collect();
        if (run("sum(9)") != want) return 8;
    }
    if (!strcmp(way, "steps") && after * 10 > before * 4) return 9;   // about half without trials
    JS_FreeContext(ctx);
    return 0;
}

// A collection between frames keeps the compiled code of a scene whose objects
// are gone, and packs what is left of the compiled code into fewer pages.
#include "quickjs.h"
#include "v8_start_steps.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static JSContext *ctx;
static int run(const std::string &src) {
    JSValue v = JS_Eval(ctx, src.c_str(), src.size(), "t.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) { printf("exception in: %.80s\n", src.c_str()); exit(2); }
    int n = 0;
    JS_ToInt32(ctx, &n, v);
    JS_FreeValue(ctx, v);
    return n;
}

int main(int argc, char **argv) {
    const bool old = argc > 1 && !strcmp(argv[1], "old");
    JS_V8_SetFlags("--allow-natives-syntax --no-concurrent-recompilation --no-concurrent-sweeping "
                   "--no-concurrent-marking --maglev-inline-api-calls --no-flush-bytecode");
    if (old) JS_V8_SetFlags("--hrpg-old-gc");
    JSRuntime *rt = JS_NewRuntime();
    ctx = JS_NewContext(rt);

    // Hidden classes that only the enemies of a finished battle had.
    run("function Enemy(i){this.hp=i;this.mp=1;this.x=2;}"
        "Enemy.prototype.sum=function(){return this.hp+this.mp+this.x};"
        "function total(a){var n=0;for(var i=0;i<a.length;i++)n+=a[i].sum();return n}"
        "%NeverOptimizeFunction(battle);function battle(){var a=[];for(var i=0;i<50;i++)a.push(new Enemy(i));return total(a)}"
        "%PrepareFunctionForOptimization(total);%PrepareFunctionForOptimization(Enemy.prototype.sum);"
        "for(var i=0;i<200;i++)battle();%OptimizeFunctionOnNextCall(total);battle();battle();0");
    // Bit 4 of the status: optimized.
    const char *status = "(%GetOptimizationStatus(total)>>4)&1";
    if (!run(status)) { printf("total() was not optimized (%x)\n", run("%GetOptimizationStatus(total)")); return 3; }
    // Finished early, marked in steps to the end, and forced from cold.
    const char *way = argc > 1 ? argv[1] : "early";
    int kept = 0;
    for (; kept < 2; ++kept) {
        run("var junk=[];for(var i=0;i<60000;i++)junk.push({a:i});junk=null;0");
        if (!strcmp(way, "forced")) JS_V8_RunGcBetweenFrames(rt);
        else {
            startSteps(ctx);
            if (!JS_V8_MarkingInSteps()) return 4;
            if (old || !strcmp(way, "steps")) while (JS_V8_MarkingInSteps()) JS_V8_PumpTasksNow(2000);
            else if (!JS_V8_FinishIncrementalGc()) return 5;
        }
        if (!run(status)) break;
    }
    printf("%s: compiled code outlived %d of 2 collections\n", way, kept);
    return kept == 2 ? 0 : 6;
}

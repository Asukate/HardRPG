// A GC that marks in steps finishes through pumped tasks alone, and the
// runtime can tell while it runs (jsbridge gives it a share of each frame).
#include "quickjs.h"
#include "v8_start_steps.h"
#include <chrono>
#include <cstdio>
#include <cstring>

int main() {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    const char *src = "var keep=[];for(var i=0;i<400000;i++)keep.push({a:i,b:[i]});keep.length";
    JSValue v = JS_Eval(ctx, src, std::strlen(src), "t.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) return 1;
    JS_FreeValue(ctx, v);
    JS_RunGC(rt);
    if (JS_V8_MarkingInSteps()) return 2;
    startSteps(ctx);
    if (!JS_V8_MarkingInSteps()) return 3;
    const auto t0 = std::chrono::steady_clock::now();
    int tasks = 0;
    while (JS_V8_MarkingInSteps()) {
        tasks += JS_V8_PumpTasksNow(2000);
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(20)) return 4;
    }
    if (tasks <= 1) return 5;
    // Out of memory while it marks: finished in one go, once, and never from
    // inside a call of the game's.
    if (JS_V8_FinishIncrementalGc()) return 6;
    startSteps(ctx);
    if (!JS_V8_MarkingInSteps()) return 7;
    uint64_t us;
    uint32_t minor, before, after;
    JS_HrpgGcStats(&us, &minor, &us, &before);
    JSValue f = JS_NewCFunction(ctx, [](JSContext *, JSValueConst, int, JSValueConst *) {
        return JS_NewBool(nullptr, JS_V8_FinishIncrementalGc());
    }, "finish", 0);
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "finish", f);
    JSValue r = JS_Eval(ctx, "finish()", 8, "f.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_ToBool(ctx, r) || !JS_V8_MarkingInSteps()) return 9;
    if (!JS_V8_FinishIncrementalGc() || JS_V8_MarkingInSteps()) return 10;
    JS_HrpgGcStats(&us, &minor, &us, &after);
    if (after != before + 1) return 11;
    printf("ok: finished after %d tasks, then in one pause\n", tasks);
    return 0;
}

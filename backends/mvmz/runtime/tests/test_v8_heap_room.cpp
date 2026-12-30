// With plenty of memory left V8 lets the script heap grow further before it
// collects by itself; otherwise nothing changes. The code cache's flag check
// must not notice. Arguments: "roomy" or "short", then "off" for the switch,
// or "double" or "less" (100 or 60 %) from a smaller heap.
#include "quickjs.h"
#include <cstdio>
#include <cstring>
#include <v8.h>

static bool run(JSContext *ctx, const char *src) {
    JSValue v = JS_Eval(ctx, src, std::strlen(src), "t.js", JS_EVAL_TYPE_GLOBAL);
    const bool ok = !JS_IsException(v);
    JS_FreeValue(ctx, v);
    return ok;
}

int main(int argc, char **argv) {
    const bool roomy = argc > 1 && !std::strcmp(argv[1], "roomy"), off = argc > 2 && !std::strcmp(argv[2], "off");
    const int percent = argc > 2 && !std::strcmp(argv[2], "double") ? 100 : 60;
    JS_V8_SetFlags(off ? "--max-old-space-size=112 --hrpg-early-cleanups" : "--max-old-space-size=112");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    const uint32_t tag = v8::ScriptCompiler::CachedDataVersionTag();
    // About 38 MB that stay, as in Termina; 24 for "double", as V8 never goes
    // more than half way to its limit.
    if (!run(ctx, "var keep=[];function add(mb){for(var i=0;i<mb;i++)keep.push(new Array(131072).fill(i+.5))}") ||
        !run(ctx, argc > 2 && !off ? "add(24)" : "add(38)")) return 1;
    JS_V8_SetHeapGrowth(roomy ? percent : 0);
    JS_RunGC(rt);
    if (v8::ScriptCompiler::CachedDataVersionTag() != tag) return 2;
    const uint32_t before = JS_V8_FullGcCount(nullptr);
    int grown = 0;
    for (; grown < 70; ++grown) {
        if (!run(ctx, "add(1)")) return 3;
        JS_V8_PumpTasksNow(200);
        if (JS_V8_MarkingInSteps() || JS_V8_FullGcCount(nullptr) != before) break;
    }
    printf("%s%s: V8 started after %d MB\n", roomy ? "roomy" : "short", off ? ", switched off" : "", grown);
    if (v8::ScriptCompiler::CachedDataVersionTag() != tag) return 4;
    if (argc > 2 && !off) return (percent == 100) == (grown >= 25) ? 0 : 6;
    return (roomy && !off) == (grown >= 18) ? 0 : 5;
}

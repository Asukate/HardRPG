// A function whose compiled code found no room in the code window may be compiled
// again once there is room. V8 itself would never compile it again ("ban").
#include "quickjs.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char **argv) {
    const bool ban = argc > 1 && !strcmp(argv[1], "ban");
    setenv("FH_CODE_RANGE_MB", "4", 1);
    if (ban) setenv("FH_CODE_BAN", "1", 1);
    JS_V8_SetFlags("--allow-natives-syntax --no-always-sparkplug --no-concurrent-recompilation --no-maglev");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    auto run = [&](const char *src) {
        JSValue v = JS_Eval(ctx, src, strlen(src), "t.js", JS_EVAL_TYPE_GLOBAL);
        int n = -1;
        if (!JS_IsException(v)) JS_ToInt32(ctx, &n, v);
        JS_FreeValue(ctx, v);
        return n;
    };
    run("function fast(f){%PrepareFunctionForOptimization(f);f(3);f(4);%OptimizeFunctionOnNextCall(f);f(5);"
        "return (%GetOptimizationStatus(f)&64)?1:0}"
        "function warm(f){for(var k=0;k<60000&&!(%GetOptimizationStatus(f)&64);k++)f(5);return (%GetOptimizationStatus(f)&64)?1:0}"
        "function make(i){var b='var s='+i+';';for(var k=0;k<60;k++)b+='s=(s*'+(3+k)+'+a)%'+(1000+i+k)+';if(s>'+k+')s-=a;';"
        "return new Function('a',b+'return s')}"
        "var hot=make(7777),keep=[],value=hot(50);0");
    const int filled = run("var n=-1,miss=0;for(var i=0;i<4000;i++){var f=make(i);keep.push(f);"
                           "miss=fast(f)?0:miss+1;if(miss==12){n=i;break}}n");
    const int whileFull = run("fast(hot)");
    run("keep=null;f=null;0");
    for (int i = 0; i < 3; ++i) JS_V8_RunGcBetweenFrames(rt);
    // By itself, as in a game: the forced way above ignores V8's ban.
    const int roomAgain = run("warm(make(9999))");
    const int after = run("warm(hot)");
    const int same = run("hot(50)===value?1:0");
    printf("%s: full after %d functions, hot while full %d, another one later %d, hot later %d, same result %d\n",
           ban ? "V8's ban" : "ours", filled, whileFull, roomAgain, after, same);
    if (filled < 5 || whileFull != 0 || roomAgain != 1 || same != 1) return 2;
    return after == (ban ? 0 : 1) ? 0 : 1;
}

// A frame that needs a little more script memory than the limit is not the end
// of the game: it finishes, the shim asks for a collection, and later frames
// may do the same again. With the switch off the program ends, as before.
#include "quickjs.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

static int play() {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    auto run = [&](const char *src) {
        JSValue v = JS_Eval(ctx, src, strlen(src), "t.js", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(v)) _exit(2);
        JS_FreeValue(ctx, v);
    };
    // Arrays of small numbers, 1 MB each: 28 held, then up to 40 for a moment.
    run("function mb(){var a=[];for(var i=0;i<16;i++)a.push(new Array(8000).fill(i));return a}"
        "var kept=[];for(var k=0;k<28;k++)kept.push(mb());");
    if (JS_V8_TakeLimitWarning()) return 3;   // not near it yet
    for (int frame = 0; frame < 6; ++frame) {
        run("(function(){var more=[];for(var k=0;k<12;k++)more.push(mb());return more.length})()");
        JS_V8_TakeLimitWarning();
        run("kept.length=8");
        JS_RunGC(rt);
        run("while(kept.length<28)kept.push(mb())");
    }
    return 0;
}

int main(int argc, char **argv) {
    const bool off = argc > 1 && !strcmp(argv[1], "off");
    setenv("FH_HEAP_MB", "36", 1);
    if (off) setenv("FH_HARD_LIMIT", "1", 1);
    const pid_t child = fork();
    if (!child) _exit(play());
    int st = 0;
    waitpid(child, &st, 0);
    const bool lived = WIFEXITED(st) && WEXITSTATUS(st) == 0;
    printf("switch %s: %s (status %x)\n", off ? "off" : "on", lived ? "played on" : "ended", st);
    return lived != off ? 0 : 1;
}

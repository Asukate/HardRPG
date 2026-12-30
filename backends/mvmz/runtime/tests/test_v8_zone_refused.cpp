// V8's compilers are refused a memory block: with the help the script goes on,
// without it V8 ends the program.
#include "quickjs.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
extern "C" int hrpg_test_zone_refusals;
extern "C" unsigned hrpg_test_zone_helps;

static int play() {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    std::string src = "function big(a){var s=0;";
    for (int i = 0; i < 3000; ++i) src += "s=s+a*" + std::to_string(i) + ";if(s>1e9)s=" + std::to_string(i) + ";";
    src += "return s}big(1)";
    hrpg_test_zone_refusals = 1000000;   // from here on every block, until somebody helps
    JSValue v = JS_Eval(ctx, src.c_str(), src.size(), "t.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) return 2;
    int32_t s = 0;
    JS_ToInt32(ctx, &s, v);
    printf("result %d, helped %u times\n", (int)s, hrpg_test_zone_helps);
    fflush(stdout);
    return s == 4498500 && hrpg_test_zone_helps ? 0 : 3;
}

int main(int argc, char **argv) {
    const bool off = argc > 1 && !strcmp(argv[1], "off");
    if (off) setenv("FH_NO_LAST_HELP", "1", 1);
    const pid_t child = fork();
    if (!child) _exit(play());
    int st = 0;
    waitpid(child, &st, 0);
    const bool lived = WIFEXITED(st) && WEXITSTATUS(st) == 0;
    printf("help %s: %s (status %x)\n", off ? "off" : "on", lived ? "went on" : "ended", st);
    return off ? !WIFSIGNALED(st) : !lived;   // without help V8 itself must have ended it
}

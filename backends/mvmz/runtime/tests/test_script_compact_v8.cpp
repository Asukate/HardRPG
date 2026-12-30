// JS_Eval keeps game scripts in their shorter form, and they run the same.
#include "quickjs.h"
#include <cstdio>
#include <cstring>
#include <string>

int main() {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    std::string s = "/*: \xE6\x97\xA5" + std::string(8000, 'x') + "\n*/\n"
        "function f() { return '\xE6\x97\xA5'; }\n"
        "[f(), f.toString().indexOf('\\\\u65e5') > 0, new Error('e').stack.indexOf('a.js:4') > 0].join()";
    int failed = 0;
    const char *const names[] = {"a.js", "<a.js:4>"};  // engine code keeps its text
    const char *const want[] = {"\xE6\x97\xA5,true,true", "\xE6\x97\xA5,false,true"};
    for (int i = 0; i < 2; ++i) {
        JSValue v = JS_Eval(ctx, s.data(), s.size(), names[i], JS_EVAL_TYPE_GLOBAL);
        const char *got = JS_ToCString(ctx, v);
        if (!got || std::strcmp(got, want[i])) { std::printf("FAIL %s: %s\n", names[i], got ? got : "exception"); failed = 1; }
        if (got) JS_FreeCString(ctx, got);
        JS_FreeValue(ctx, v);
    }
    if (!failed) std::puts("script_compact_v8 ok");
    return failed;
}

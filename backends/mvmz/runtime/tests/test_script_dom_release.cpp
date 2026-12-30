// Executed inline <script> DOM textContent/innerHTML release:
// After document.body.appendChild(script) executes a large inline script,
// its innerHTML/textContent is compressed out of the V8 heap behind a lazy
// getter so reading it back still yields the exact original text and writing
// replaces it normally.
#include "quickjs.h"
#include "jsbridge.h"
#include "dom_shim.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

static bool evalOk(JSContext *ctx, const char *what, const char *script) {
    JSValue v = JS_Eval(ctx, script, std::strlen(script), "<test>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, e);
        std::printf("FAIL %s: exception %s\n", what, s ? s : "?");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, e);
        return false;
    }
    const bool ok = JS_IsBool(v) && JS_ToBool(ctx, v) == 1;
    if (!ok) {
        const char *s = JS_ToCString(ctx, v);
        std::printf("FAIL %s: %s\n", what, s ? s : "?");
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, v);
    return ok;
}

int main() {
    // Subprocess check before V8 threads start: FH_EAGER_JSON=1 disables lazy_json.
    pid_t pid = fork();
    if (pid == 0) {
        setenv("FH_EAGER_JSON", "1", 1);
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        dom::Window win;
        jsbridge::install(ctx, &win);
        bool ok = evalOk(ctx, "FH_EAGER_JSON=1 disables lazy_json install",
            "typeof __hrpgLazyJsonPrepareMem === 'undefined'");
        std::_Exit(ok ? 0 : 1);
    }
    int status = 0;
    bool bad = false;
    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::printf("FAIL FH_EAGER_JSON subprocess\n");
        bad = true;
    }

    unsetenv("FH_EAGER_JSON");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    dom::Window win;
    jsbridge::install(ctx, &win);
    bad |= !evalOk(ctx, "inline <script> executes and defers innerHTML cleanly",
        "(function(){"
        "var pad = '// ' + 'x'.repeat(16384) + '\\n';"
        "var src = pad + 'globalThis.__inlineRan = 42;';"
        "var s = document.createElement('script');"
        "s.innerHTML = src;"
        "document.body.appendChild(s);"
        "if (globalThis.__inlineRan !== 42) return 'did not run';"
        "var d = Object.getOwnPropertyDescriptor(s, 'innerHTML');"
        "if (!d || typeof d.get !== 'function') return 'innerHTML not deferred';"
        "if (s.innerHTML !== src) return 'read-back mismatch';"
        "var d2 = Object.getOwnPropertyDescriptor(s, 'innerHTML');"
        "if (!d2 || typeof d2.get === 'function' || d2.value !== src) return 'not materialized';"
        "s.innerHTML = 'replaced';"
        "if (s.innerHTML !== 'replaced') return 'set failed';"
        "return true;"
        "})()");

    bad |= !evalOk(ctx, "inline <script> textContent also defers and allows overwrite before read",
        "(function(){"
        "var src = '// ' + 'y'.repeat(12000) + '\\nglobalThis.__tcRan = 99;';"
        "var s = document.createElement('script');"
        "s.textContent = src;"
        "document.body.appendChild(s);"
        "if (globalThis.__tcRan !== 99) return 'did not run';"
        "var d = Object.getOwnPropertyDescriptor(s, 'textContent');"
        "if (!d || typeof d.get !== 'function') return 'textContent not deferred';"
        "s.textContent = 'overwritten';"
        "if (s.textContent !== 'overwritten') return 'overwrite failed';"
        "return true;"
        "})()");

    bad |= !evalOk(ctx, "currentScript mutation, onload mutation, lone surrogate, freeze, and re-eval",
        "(function(){"
        "var s1 = document.createElement('script');"
        "var src1 = '// ' + 'a'.repeat(8192) + '\\n' + 'if (document.currentScript) globalThis.__seenLen = document.currentScript.innerHTML.length; globalThis.__runs = (globalThis.__runs || 0) + 1;';"
        "s1.innerHTML = src1; document.body.appendChild(s1);"
        "if (globalThis.__seenLen !== src1.length || globalThis.__runs !== 1) return 'currentScript fail';"
        "eval(s1.innerHTML);"
        "if (globalThis.__runs !== 2) return 're-eval fail';"
        "var s2 = document.createElement('script');"
        "s2.innerHTML = '// ' + 'b'.repeat(8192) + '\\ndocument.currentScript.innerHTML = \"cleared\";';"
        "document.body.appendChild(s2);"
        "if (s2.innerHTML !== 'cleared') return 'script mutation overwritten';"
        "var s3 = document.createElement('script');"
        "s3.innerHTML = '// ' + 'c'.repeat(8192) + '\\nglobalThis.__c = 1;';"
        "s3.onload = function(){ s3.innerHTML = 'after-onload'; };"
        "document.body.appendChild(s3);"
        "if (s3.innerHTML !== 'after-onload') return 'onload mutation overwritten';"
        "var s4 = document.createElement('script');"
        "var src4 = '// ' + 'd'.repeat(8192) + '\\nglobalThis.__d = \"' + String.fromCharCode(0xD800) + '\";';"
        "s4.innerHTML = src4; document.body.appendChild(s4);"
        "if (s4.innerHTML !== src4) return 'lone surrogate corrupted';"
        "var s5 = document.createElement('script');"
        "var src5 = '// ' + 'e'.repeat(8192) + '\\nglobalThis.__e = 1;';"
        "s5.innerHTML = src5; document.body.appendChild(s5);"
        "Object.freeze(s5);"
        "if (s5.innerHTML !== src5 || s5.innerHTML !== src5) return 'frozen read fail';"
        "return true;"
        "})()");

    std::printf("%s\n", bad ? "RESULT FAIL" : "RESULT PASS");
    std::fflush(stdout);
    std::_Exit(bad ? 1 : 0);
}

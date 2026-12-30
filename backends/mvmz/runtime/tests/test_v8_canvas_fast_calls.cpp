// Canvas methods called from optimised code (V8 fast calls) must do what the
// ordinary call does, arguments they do not declare included.
#include "jsbridge.h"
#include "canvas2d.h"
#include "dom_shim.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

static const char *kScript = R"JS(
(function () {
    function ctx() {
        const c = document.createElement('canvas');
        c.width = 32; c.height = 32;
        const x = c.getContext('2d');
        x.fillStyle = '#ff0000';
        return x;
    }
    function rings(x) { x.beginPath(); x.rect(0, 0, 32, 32); x.rect(8, 8, 16, 16); }
    function fill(x) { rings(x); x.fill('evenodd'); }
    function plain(x) { rings(x); x.fill(); }
    function centre(f) { const x = ctx(); f(x); return x.getImageData(16, 16, 1, 1).data[3]; }
    const out = [];
    for (const [f, want] of [[fill, 0], [plain, 255]]) {
        %PrepareFunctionForOptimization(f);
        const before = centre(f);
        centre(f);
        %OptimizeFunctionOnNextCall(f);
        const after = centre(f);
        if (before !== want || after !== want)
            out.push(f.name + ' interpreted=' + before + ' optimised=' + after + ' want=' + want);
    }
    return out.join('; ');
})()
)JS";

int main() {
    dom::Window window;
    canvas2d::init();
    JS_V8_SetFlags("--allow-natives-syntax");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    jsbridge::install(ctx, &window);
    JSValue v = JS_Eval(ctx, kScript, std::strlen(kScript), "<test>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) v = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, v);
    const bool ok = s && !*s;
    std::printf("%s\n", ok ? "ok" : s ? s : "?");
    std::fflush(stdout);
    std::_Exit(ok ? 0 : 1);
}

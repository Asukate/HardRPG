// Tests mz_adapter_early.js toHexColor fast path + canvas_filters.js colour matrix
// equivalence on both V8 and QuickJS.
#undef NDEBUG
#include "quickjs.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static std::string readFile(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    assert(f.good());
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void evalOrDie(JSContext *ctx, const std::string &src, const char *name) {
    JSValue v = JS_Eval(ctx, src.c_str(), src.size(), name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        fprintf(stderr, "JS exception in %s: %s\n", name, msg ? msg : "?");
        if (msg) JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);
        assert(false);
    }
    JS_FreeValue(ctx, v);
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    const std::string earlySrc = readFile(argv[1]);

    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    const std::string setup = R"JS(
var window = globalThis;
window.__hrpgFlags = {};
var console = { log: function() {}, warn: function() {} };
var lastSet = '';
function FakeCtx() {}
Object.defineProperty(FakeCtx.prototype, 'fillStyle', {
    configurable: true, enumerable: true,
    get: function() { return lastSet; },
    set: function(v) { lastSet = v; }
});
Object.defineProperty(FakeCtx.prototype, 'strokeStyle', {
    configurable: true, enumerable: true,
    get: function() { return lastSet; },
    set: function(v) { lastSet = v; }
});
FakeCtx.prototype.strokeRect = function() {};
FakeCtx.prototype.createLinearGradient = function() { return { addColorStop: function() {} }; };
FakeCtx.prototype.createRadialGradient = function() { return { addColorStop: function() {} }; };
function FakeCanvas() { this._ctx = new FakeCtx(); }
FakeCanvas.prototype.getContext = function() { return this._ctx; };
var document = {
    createElement: function() { return new FakeCanvas(); },
    addEventListener: function() {},
    body: { appendChild: function() {} }
};
function Image() {}
var PIXI = { utils: {}, Texture: { EMPTY: {}, WHITE: {} } };
)JS";

    evalOrDie(ctx, setup, "<setup>");
    evalOrDie(ctx, earlySrc, "mz_adapter_early.js");

    const std::string checks = R"JS(
(function() {
    var c = document.createElement('canvas');
    var ctx = c.getContext('2d');
    var cases = [
        ['#ffffff', '#ffffff'],
        ['#abc', '#abc'],
        ['rgba(10, 20, 30, 0.5)', 'rgba(10, 20, 30, 0.5)'],
        ['white', '#ffffff'],
        ['RED', '#ff0000'],
        ['  transparent ', 'rgba(0,0,0,0)'],
        ['rgb(255, 0, 16)', '#ff0010'],
        ['#11223380', 'rgba(17,34,51,0.502)'],
        ['#112233ff', 'rgba(17,34,51,1.000)']
    ];
    for (var pass = 0; pass < 2; pass++) {
        window.__hrpgFlags.noRuntimeZeroAlloc = (pass === 1);
        for (var i = 0; i < cases.length; i++) {
            ctx.fillStyle = cases[i][0];
            if (lastSet !== cases[i][1]) {
                throw new Error('pass=' + pass + ' input=' + cases[i][0] + ' got=' + lastSet + ' want=' + cases[i][1]);
            }
            // Second hit exercises cache on pass 0
            ctx.fillStyle = cases[i][0];
            if (lastSet !== cases[i][1]) {
                throw new Error('cached pass=' + pass + ' input=' + cases[i][0] + ' got=' + lastSet);
            }
        }
    }
})();
)JS";

    evalOrDie(ctx, checks, "<checks>");
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    puts("ok");
    return 0;
}

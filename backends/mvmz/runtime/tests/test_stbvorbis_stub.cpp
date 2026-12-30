// Native stbvorbis fast-stub regression test:
// Verifies that evalFile() stubs stbvorbis_stream.js and stbvorbis.js with both
// decodeStream(cb) and decode(buf[, cb]) forms, preserves ArrayBufferView slice
// bounds, and respects the FH_SCRIPTED_VORBIS off switch.
#include "quickjs.h"
#include "jsbridge.h"
#include "dom_shim.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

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
    unsetenv("FH_SCRIPTED_VORBIS");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    dom::Window win;
    jsbridge::install(ctx, &win);

    bool bad = false;

    // 1. stbvorbis_stream.js stub must define both decodeStream and decode(buf, cb).
    auto rStream = jsbridge::evalFile(ctx, "js/plugins/stbvorbis_stream.js");
    if (!rStream.ok) {
        std::printf("FAIL stream evalFile: %s\n", rStream.error.c_str());
        bad = true;
    }
    bad |= !evalOk(ctx, "stream stub exposes decodeStream and 2-arg decode(buf, cb)",
        "(function(){"
        "if (!globalThis.stbvorbis) return 'missing stbvorbis';"
        "if (typeof stbvorbis.decodeStream !== 'function') return 'missing decodeStream';"
        "if (typeof stbvorbis.decode !== 'function') return 'missing decode';"
        "var seen = [];"
        "var origDS = stbvorbis.decodeStream;"
        "stbvorbis.decodeStream = function(cb){"
        "  return function(inp){ seen.push(inp); if (inp && inp.eof) cb({data:null,sampleRate:0,eof:true,error:null}); };"
        "};"
        "var gotEof = false;"
        "var payload = new Uint8Array([1,2,3,4]);"
        "stbvorbis.decode(payload, function(ev){ if (ev && ev.eof) gotEof = true; });"
        "stbvorbis.decodeStream = origDS;"
        "if (!gotEof) return '2-arg decode did not deliver eof';"
        "if (seen.length !== 2 || seen[0].data !== payload || seen[0].eof !== false || !seen[1].eof) return 'bad decodeStream feed';"
        "return true;"
        "})()");

    // 2. stbvorbis.js stub must handle 1-arg Promise decode with ArrayBufferView slices (DataView).
    auto rWhole = jsbridge::evalFile(ctx, "js/plugins/stbvorbis.js");
    if (!rWhole.ok) {
        std::printf("FAIL whole evalFile: %s\n", rWhole.error.c_str());
        bad = true;
    }
    bad |= !evalOk(ctx, "whole stub decodes DataView slice without copying elements as numbers",
        "(function(){"
        "var captured = null;"
        "var origNative = globalThis.__nativeVorbisDecode;"
        "globalThis.__nativeVorbisDecode = function(parts){"
        "  captured = parts && parts[0];"
        "  return { data: [new Float32Array([0.25, -0.25])], sampleRate: 44100 };"
        "};"
        "var backing = new Uint8Array([9, 9, 79, 103, 103, 83, 9]);"
        "var dv = new DataView(backing.buffer, 2, 4);"
        "var p = stbvorbis.decode(dv);"
        "globalThis.__nativeVorbisDecode = origNative;"
        "if (!p || typeof p.then !== 'function') return 'did not return Promise';"
        "if (!(captured instanceof Uint8Array)) return 'not Uint8Array';"
        "if (captured.byteLength !== 4 || captured[0] !== 79 || captured[3] !== 83) return 'wrong slice bytes: ' + Array.from(captured).join(',');"
        "return true;"
        "})()");

    // 3. FH_SCRIPTED_VORBIS=1 disables the stub (non-existent path fails to read from disk).
    setenv("FH_SCRIPTED_VORBIS", "1", 1);
    auto rOff = jsbridge::evalFile(ctx, "nonexistent/path/stbvorbis_stream.js");
    if (rOff.ok) {
        std::printf("FAIL off-switch: FH_SCRIPTED_VORBIS=1 still stubbed nonexistent path\n");
        bad = true;
    }
    unsetenv("FH_SCRIPTED_VORBIS");

    std::printf("%s\n", bad ? "RESULT FAIL" : "RESULT PASS");
    std::fflush(stdout);
    std::_Exit(bad ? 1 : 0);
}
